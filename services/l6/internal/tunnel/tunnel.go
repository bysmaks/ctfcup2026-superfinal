// Package tunnel is the client side of the l6 wire protocol. Every session
// of the process leaves through one UDP socket — the source port the l4
// filter keeps its state by — and carries gRPC calls as CALL/SEND/END frames.
package tunnel

import (
	"crypto/rand"
	"encoding/binary"
	"errors"
	"net"
	"slices"
	"sync"
	"sync/atomic"
	"time"

	"ctfcup26/l6/internal/arq"
	"ctfcup26/l6/internal/frame"
)

func init() { keepaliveEvery.Store(int64(5 * time.Second)) }

func randomNonce() uint32 {
	var b [4]byte
	rand.Read(b[:])
	return binary.BigEndian.Uint32(b[:])
}

var (
	// keepaliveEvery is how often an idle session pings the proxy, in
	// nanoseconds. Tests shorten it.
	keepaliveEvery atomic.Int64
	// dialTimeout is how long a session waits for its HELLO_ACK.
	dialTimeout = 15 * time.Second
	// maxOrphans bounds the frames parked until HELLO_ACK names their sid.
	maxOrphans = 32
	// maxRetired bounds the remembered sids of closed sessions.
	maxRetired = 256
	// sourcePort is the UDP port every session leaves from; 0 lets the
	// first Dial pick one for the process.
	sourcePort int
)

// SetSourcePort pins the UDP source port every session of the process leaves
// from. The l4 filter keeps its state per source port, so a session on a
// fresh port turns up there without a state and is dropped. Call it before
// the first Dial.
func SetSourcePort(port int) { sourcePort = port }

// LocalPort is the source port sessions leave from; 0 until the first Dial.
func LocalPort() int {
	shared.Lock()
	defer shared.Unlock()
	if shared.pc == nil {
		return 0
	}
	return shared.pc.LocalAddr().(*net.UDPAddr).Port
}

// Event is one result of Call.Recv: a message, response headers, or the
// call's FIN.
type Event struct {
	Kind   string // "data", "headers", "fin"
	Msg    []byte // data
	Pairs  []frame.Pair
	Status uint32 // fin
	MsgStr string // fin
}

// Session is one session to the proxy, carried over the process's socket.
type Session struct {
	ep     *arq.Endpoint
	nonce  uint32
	maxPay int

	sid atomic.Uint32

	mu      sync.Mutex
	calls   map[uint16]*Call
	nextCID uint16

	closed chan struct{}
}

// link is the process's socket toward the proxy and who is talking over it.
type link struct {
	sync.Mutex
	pc      *net.UDPConn
	raddr   string
	bySid   map[uint32]*Session
	pending []*Session // sent HELLO and waiting, in order: HELLO_ACK names no nonce
	orphans [][]byte   // frames whose sid is not known yet
	retired []uint32   // sids of closed sessions, oldest first
}

var (
	shared   link
	openLink sync.Mutex
)

// conn is the process's socket toward the proxy: opened on first use,
// reopened when another proxy is addressed.
func conn(proxyAddr string) (*net.UDPConn, error) {
	openLink.Lock()
	defer openLink.Unlock()
	if pc := shared.socketFor(proxyAddr); pc != nil {
		return pc, nil
	}
	shared.drop()
	raddr, err := net.ResolveUDPAddr("udp", proxyAddr)
	if err != nil {
		return nil, err
	}
	pc, err := net.DialUDP("udp", &net.UDPAddr{Port: sourcePort}, raddr)
	if err != nil {
		return nil, err
	}
	shared.reset(pc, proxyAddr)
	go readLink(pc)
	return pc, nil
}

func readLink(pc *net.UDPConn) {
	buf := make([]byte, 1500)
	for {
		n, err := pc.Read(buf)
		if err != nil {
			shared.drop()
			return
		}
		shared.deliver(buf[:n])
	}
}

func (l *link) socketFor(proxyAddr string) *net.UDPConn {
	l.Lock()
	defer l.Unlock()
	if l.pc != nil && l.raddr == proxyAddr {
		return l.pc
	}
	return nil
}

func (l *link) reset(pc *net.UDPConn, proxyAddr string) {
	l.Lock()
	defer l.Unlock()
	l.pc, l.raddr = pc, proxyAddr
	l.bySid = map[uint32]*Session{}
	l.pending, l.orphans, l.retired = nil, nil, nil
}

// drop closes the socket and fails every session on it.
func (l *link) drop() {
	l.Lock()
	pc := l.pc
	l.pc, l.raddr = nil, ""
	sessions := make([]*Session, 0, len(l.bySid)+len(l.pending))
	for _, s := range l.bySid {
		sessions = append(sessions, s)
	}
	sessions = append(sessions, l.pending...)
	l.bySid, l.pending, l.orphans, l.retired = map[uint32]*Session{}, nil, nil, nil
	l.Unlock()
	if pc != nil {
		pc.Close()
	}
	for _, s := range sessions {
		s.fail()
	}
}

// deliver hands a datagram to its session. Only HELLO_ACK can name a
// session: it goes to the one that sent HELLO first.
func (l *link) deliver(data []byte) {
	f, err := frame.Decode(data)
	if err != nil {
		return
	}
	l.Lock()
	s := l.bySid[f.SID]
	if s == nil && f.Type == frame.THelloAck {
		s = l.admit(f.SID)
	}
	if s == nil && f.Type == frame.TErr && len(l.pending) > 0 {
		s = l.pending[0] // the proxy refused a HELLO: that session has no sid yet
	}
	if s == nil {
		// the proxy ACKs the HELLO before its HELLO_ACK can reach us
		if f.Type != frame.THelloAck && f.Type != frame.TErr && len(l.orphans) < maxOrphans {
			l.orphans = append(l.orphans, append([]byte(nil), data...))
		}
		l.Unlock()
		return
	}
	l.Unlock()
	s.feed(data)
}

// admit gives a new sid to the session that sent HELLO first and lets
// through the frames that outpaced the HELLO_ACK.
func (l *link) admit(sid uint32) *Session {
	if len(l.pending) == 0 || slices.Contains(l.retired, sid) {
		return nil
	}
	s := l.pending[0]
	l.pending = l.pending[1:]
	l.bySid[sid] = s
	s.sid.Store(sid)
	s.ep.SetSID(sid)
	orphans := l.orphans
	l.orphans = nil
	for _, data := range orphans {
		if f, err := frame.Decode(data); err == nil && f.SID == sid {
			s.feed(data)
		} else {
			l.orphans = append(l.orphans, data)
		}
	}
	return s
}

// forget takes a closing session off the link. Its sid stays remembered for
// a while, so a late HELLO_ACK of its own is not handed to whoever dials next.
func (l *link) forget(s *Session) {
	l.Lock()
	defer l.Unlock()
	if i := slices.Index(l.pending, s); i >= 0 {
		l.pending = slices.Delete(l.pending, i, i+1)
	}
	if sid := s.sid.Load(); sid != 0 {
		delete(l.bySid, sid)
		l.retired = append(l.retired, sid)
		if len(l.retired) > maxRetired {
			l.retired = l.retired[1:]
		}
	}
}

// Dial opens a session on the process's socket: HELLO with a random client
// nonce (the gateway NATs everyone through one address, so sessions route by
// nonce, not by source), then wait for HELLO_ACK.
func Dial(proxyAddr string) (*Session, error) {
	pc, err := conn(proxyAddr)
	if err != nil {
		return nil, err
	}
	s := &Session{nonce: randomNonce(), calls: map[uint16]*Call{}, closed: make(chan struct{})}
	s.ep = arq.NewEndpoint(func(b []byte) { pc.Write(b) }, 16)
	go s.ep.Run()

	shared.Lock()
	shared.pending = append(shared.pending, s)
	shared.Unlock()
	s.ep.Send(&frame.Frame{Type: frame.THello, MaxPay: 512, Window: 16, Nonce: s.nonce})
	select {
	case f := <-s.ep.Deliver():
		if f.Type != frame.THelloAck {
			shared.forget(s)
			s.ep.Close()
			if f.Type == frame.TErr {
				return nil, errors.New("proxy: " + f.Msg)
			}
			return nil, errors.New("proxy did not ack HELLO")
		}
		s.maxPay = int(f.MaxPay)
	case <-time.After(dialTimeout):
		shared.forget(s)
		s.ep.Close()
		return nil, errors.New("proxy unreachable")
	}
	go s.dispatch()
	go s.keepalive()
	return s, nil
}

// feed hands the ARQ only the frames of this session: behind the gateway all
// sessions arrive on the same socket, and a late frame of another session
// must not pass for ours.
func (s *Session) feed(data []byte) {
	f, err := frame.Decode(data)
	if err != nil || f.SID != s.sid.Load() {
		return
	}
	s.ep.HandleDatagram(data)
}

func (s *Session) keepalive() {
	t := time.NewTicker(time.Duration(keepaliveEvery.Load()))
	defer t.Stop()
	for {
		select {
		case <-t.C:
			s.ep.Ping(s.sid.Load())
		case <-s.closed:
			return
		}
	}
}

func (s *Session) dispatch() {
	for {
		select {
		case f := <-s.ep.Deliver():
			switch f.Type {
			case frame.TData, frame.TMeta, frame.TFin:
				if cl := s.call(f.CID); cl != nil {
					select {
					case cl.frames <- f:
					case <-s.closed:
						return
					}
				}
			case frame.TErr, frame.TBye:
				// session-level failure: fail every call
				s.Close()
				return
			}
		case <-s.closed:
			return
		}
	}
}

// Close tears the session down (BYE is best-effort).
func (s *Session) Close() {
	select {
	case <-s.closed:
		return
	default:
	}
	sid := s.sid.Load()
	s.ep.Send(&frame.Frame{Type: frame.TBye, SID: sid})
	go repeatBye(s.ep, sid)
	shared.forget(s)
	s.ep.Close()
	close(s.closed)
}

// byeRepeatDelays is when Close sends its BYE again. BYE is a control frame
// and the ARQ never retransmits it: over the radio one of three survives, and
// the proxy does not keep the session for its whole idle timeout.
var byeRepeatDelays = []time.Duration{40 * time.Millisecond, 160 * time.Millisecond}

func repeatBye(ep *arq.Endpoint, sid uint32) {
	for _, delay := range byeRepeatDelays {
		time.Sleep(delay)
		ep.Send(&frame.Frame{Type: frame.TBye, SID: sid})
	}
}

// fail ends the session without a BYE: the socket is gone.
func (s *Session) fail() {
	select {
	case <-s.closed:
		return
	default:
	}
	s.ep.Close()
	close(s.closed)
}

// Call starts a call with the given pairs (dst, svc, m, timeout, metadata).
func (s *Session) Call(pairs []frame.Pair) *Call {
	s.mu.Lock()
	s.nextCID++
	cid := s.nextCID
	cl := &Call{cid: cid, sess: s, frames: make(chan *frame.Frame, 64)}
	s.calls[cid] = cl
	s.mu.Unlock()
	s.ep.Send(&frame.Frame{Type: frame.TCall, SID: s.sid.Load(), CID: cid, Pairs: pairs})
	return cl
}

func (s *Session) call(cid uint16) *Call {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.calls[cid]
}

// Call is one gRPC call on a Session.
type Call struct {
	cid    uint16
	sess   *Session
	frames chan *frame.Frame
	buf    []byte
	accum  bool
}

// Send sends one message (chunked into SEND frames).
func (c *Call) Send(msg []byte) {
	s := c.sess
	max := s.maxPay - 3
	if max < 16 {
		max = 509
	}
	if len(msg) == 0 {
		s.ep.Send(&frame.Frame{Type: frame.TSend, SID: s.sid.Load(), CID: c.cid, MFlags: frame.FlagFirst | frame.FlagLast})
		return
	}
	for off := 0; off < len(msg); off += max {
		end := off + max
		if end > len(msg) {
			end = len(msg)
		}
		var fl uint8
		if off == 0 {
			fl |= frame.FlagFirst
		}
		if end == len(msg) {
			fl |= frame.FlagLast
		}
		s.ep.Send(&frame.Frame{Type: frame.TSend, SID: s.sid.Load(), CID: c.cid, MFlags: fl, Payload: msg[off:end]})
	}
}

// HalfClose marks the client done sending (END frame).
func (c *Call) HalfClose() {
	c.sess.ep.Send(&frame.Frame{Type: frame.TEnd, SID: c.sess.sid.Load(), CID: c.cid})
}

// Cancel aborts the call.
func (c *Call) Cancel() {
	c.sess.ep.Send(&frame.Frame{Type: frame.TCancel, SID: c.sess.sid.Load(), CID: c.cid})
}

// Recv waits for the next event: a reassembled message, response headers,
// or the FIN that ends the call. Returns nil, nil after FIN (subsequent
// calls are no-ops), an error when the session died.
func (c *Call) Recv() (*Event, error) {
	for {
		select {
		case f := <-c.frames:
			switch f.Type {
			case frame.TData:
				if f.MFlags&frame.FlagFirst != 0 {
					c.buf = nil
					c.accum = true
				}
				if c.accum {
					c.buf = append(c.buf, f.Payload...)
				}
				if f.MFlags&frame.FlagLast != 0 {
					msg := c.buf
					c.buf, c.accum = nil, false
					return &Event{Kind: "data", Msg: msg}, nil
				}
			case frame.TMeta:
				return &Event{Kind: "headers", Pairs: f.Pairs}, nil
			case frame.TFin:
				return &Event{Kind: "fin", Status: f.Status, MsgStr: f.Msg}, nil
			}
		case <-c.sess.closed:
			return nil, errors.New("tunnel closed")
		}
	}
}
