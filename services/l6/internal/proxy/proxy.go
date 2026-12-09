// Package proxy is the l6 translation proxy: it takes CALL/SEND/END frames
// over UDP and turns them into real gRPC calls over TCP toward the backend
// named in each CALL frame — after enforcing the dst rule and the ticket
// gate. The bug lives in handleCall: the dst rule and the dialer read
// different copies of the same frame's pairs.
package proxy

import (
	"context"
	"errors"
	"fmt"
	"io"
	"net"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/status"

	"ctfcup26/l6/internal/arq"
	"ctfcup26/l6/internal/frame"
	"ctfcup26/l6/internal/rawcodec"
)

type Config struct {
	Listen      string            // ":7778"
	Backend     string            // "dummy:50051" — where the client is supposed to go
	DeskAddr    string            // "l5:7777" — the ticket desk (gate)
	CoreFlag    string            // served in response headers once a staff call reaches a non-default backend
	MaxPay      int               // payload bytes per SEND/DATA frame (radio MTU!)
	Window      int               // ARQ window
	Relays      map[string]string // relay alias → UDP address (empty by default)
	IdleTimeout time.Duration
	MaxSessions int
	// EvictIdle is how long a session must have been silent before a full
	// table may drop it for a newcomer.
	EvictIdle time.Duration
}

func (c *Config) fillDefaults() {
	if c.Listen == "" {
		c.Listen = ":7778"
	}
	if c.Backend == "" {
		c.Backend = "dummy:50051"
	}
	if c.DeskAddr == "" {
		c.DeskAddr = "l5:7777"
	}
	if c.MaxPay < 64 {
		c.MaxPay = 512
	}
	if c.Window < 1 {
		c.Window = 16
	}
	if c.IdleTimeout < 5*time.Second {
		c.IdleTimeout = 60 * time.Second
	}
	if c.MaxSessions < 1 {
		c.MaxSessions = DefaultMaxSessions
	}
	if c.EvictIdle <= 0 {
		c.EvictIdle = DefaultEvictIdle
	}
}

type Proxy struct {
	cfg  Config
	pc   *net.UDPConn
	gate *Gate

	mu       sync.Mutex
	sessions map[uint32]*session // by sid
	byNonce  map[uint32]*session // by HELLO nonce (the gateway NATs everyone)
	nextSid  uint32
	conns    map[string]*grpc.ClientConn
}

func New(cfg Config) (*Proxy, error) {
	cfg.fillDefaults()
	return &Proxy{
		cfg:      cfg,
		gate:     NewGate(cfg.DeskAddr, cfg.Backend, 30*time.Second),
		sessions: map[uint32]*session{},
		byNonce:  map[uint32]*session{},
		conns:    map[string]*grpc.ClientConn{},
	}, nil
}

// Listen binds the UDP socket.
func (p *Proxy) Listen(addr string) error {
	pc, err := net.ListenPacket("udp", addr)
	if err != nil {
		return err
	}
	p.pc = pc.(*net.UDPConn)
	go p.reap()
	return nil
}

// Addr returns the bound UDP address (after Listen).
func (p *Proxy) Addr() net.Addr { return p.pc.LocalAddr() }

// Serve runs the datagram loop.
func (p *Proxy) Serve() error {
	buf := make([]byte, 1500)
	for {
		n, from, err := p.pc.ReadFromUDP(buf)
		if err != nil {
			return err
		}
		p.handleDatagram(buf[:n], from)
	}
}

func (p *Proxy) handleDatagram(data []byte, from *net.UDPAddr) {
	f, err := frame.Decode(data)
	if err != nil {
		return // malformed datagram, drop; a real sender retransmits
	}
	if f.Type == frame.THello {
		// HELLO routes by the client nonce: everyone arrives through the
		// same gateway address, and retransmitted HELLOs must not mint new
		// sessions.
		p.mu.Lock()
		s := p.byNonce[f.Nonce]
		p.mu.Unlock()
		if s == nil {
			s = p.newSession(from, f.Nonce)
		}
		if s != nil {
			s.ep.HandleDatagram(data)
		}
		return
	}
	p.mu.Lock()
	s := p.sessions[f.SID]
	p.mu.Unlock()
	if s == nil {
		// an ACK, PONG or BYE for a session that is gone needs no answer:
		// answering turns stray control into an ERR/ACK ping-pong
		if frame.IsControl(f.Type) && f.Type != frame.TPing {
			return
		}
		p.pc.WriteToUDP(frame.Encode(&frame.Frame{Type: frame.TErr, SID: f.SID, Code: 1, Msg: "unknown session"}), from)
		return
	}
	s.ep.HandleDatagram(data)
}

// newSession answers a HELLO. A full table makes room only for a session
// that has been silent for EvictIdle — one whose client is gone or lost its
// BYE; a session that is still talking belongs to someone's call in flight,
// maybe another team's. Then the newcomer is told the proxy is busy.
func (p *Proxy) newSession(from *net.UDPAddr, nonce uint32) *session {
	p.mu.Lock()
	defer p.mu.Unlock()
	if len(p.sessions) >= p.cfg.MaxSessions {
		oldest := p.idlestLocked()
		if oldest == nil || time.Since(oldest.ep.LastActive()) < p.cfg.EvictIdle {
			busy := frame.Encode(&frame.Frame{Type: frame.TErr, SID: 0, Code: 2, Msg: "proxy busy"})
			p.pc.WriteToUDP(busy, from)
			return nil
		}
		p.closeSessionLocked(oldest)
	}
	p.nextSid++
	s := &session{
		sid:   p.nextSid,
		nonce: nonce,
		addr:  from,
		calls: map[uint16]*call{},
		done:  make(chan struct{}),
	}
	s.ep = arq.NewEndpoint(func(b []byte) { p.pc.WriteToUDP(b, s.addr) }, p.cfg.Window)
	s.ep.SetSID(s.sid)
	p.sessions[s.sid] = s
	p.byNonce[nonce] = s
	go s.ep.Run()
	go p.dispatch(s)
	return s
}

func (p *Proxy) idlestLocked() *session {
	var oldest *session
	for _, s := range p.sessions {
		if oldest == nil || s.ep.LastActive().Before(oldest.ep.LastActive()) {
			oldest = s
		}
	}
	return oldest
}

func (p *Proxy) closeSession(s *session) {
	p.mu.Lock()
	p.closeSessionLocked(s)
	p.mu.Unlock()
}

func (p *Proxy) closeSessionLocked(s *session) {
	if _, ok := p.sessions[s.sid]; !ok {
		return
	}
	delete(p.sessions, s.sid)
	delete(p.byNonce, s.nonce)
	s.ep.Close()
	close(s.done)
}

func (p *Proxy) reap() {
	for {
		time.Sleep(10 * time.Second)
		p.mu.Lock()
		for _, s := range p.sessions {
			if time.Since(s.ep.LastActive()) > p.cfg.IdleTimeout {
				p.closeSessionLocked(s)
			}
		}
		p.mu.Unlock()
	}
}

// dispatch is the per-session frame loop: ARQ delivers frames in order, so a
// CALL is always seen before its SENDs.
func (p *Proxy) dispatch(s *session) {
	for {
		select {
		case f := <-s.ep.Deliver():
			if f.Type == frame.TBye {
				p.closeSession(s)
				return
			}
			p.handleFrame(s, f)
		case <-s.done:
			return
		}
	}
}

func (p *Proxy) handleFrame(s *session, f *frame.Frame) {
	switch f.Type {
	case frame.THello:
		s.ep.Send(&frame.Frame{
			Type: frame.THelloAck, SID: s.sid,
			MaxPay: uint16(p.cfg.MaxPay), Window: uint8(p.cfg.Window),
		})
	case frame.TCall:
		p.handleCall(s, f)
	case frame.TSend:
		p.handleSend(s, f)
	case frame.TEnd:
		if cl := s.call(f.CID); cl != nil {
			cl.stream.CloseSend()
		}
	case frame.TCancel:
		if cl := s.call(f.CID); cl != nil {
			cl.cancel()
			s.dropCall(f.CID)
		}
	}
}

// ---- the call pipeline ----

// callInfo is the decoded form of a CALL frame.
type callInfo struct {
	Dst     string
	Svc     string
	M       string
	Timeout int
	Meta    map[string]string
}

// decodePairs builds the call from the flat pair list. Duplicate keys: the
// LAST value wins.
func decodePairs(pairs []frame.Pair) *callInfo {
	c := &callInfo{Meta: map[string]string{}}
	for _, pr := range pairs {
		switch pr.Key {
		case "dst":
			c.Dst = pr.Val
		case "svc":
			c.Svc = pr.Val
		case "m":
			c.M = pr.Val
		case "timeout":
			n, _ := strconv.Atoi(pr.Val)
			c.Timeout = n
		default:
			c.Meta[pr.Key] = pr.Val
		}
	}
	return c
}

// DefaultMaxSessions is how many sessions the proxy keeps at once, over all
// teams; DefaultEvictIdle is how long one must be silent before a full table
// may drop it.
const (
	DefaultMaxSessions = 512
	DefaultEvictIdle   = 10 * time.Second
)

var (
	svcRe     = regexp.MustCompile(`^[A-Za-z0-9_.]{1,64}$`)
	metaKeyRe = regexp.MustCompile(`^[a-z0-9-]{1,32}$`)
	printable = regexp.MustCompile(`^[\x20-\x7e]*$`)
)

func validateCall(c *callInfo) error {
	if !svcRe.MatchString(c.Svc) {
		return errors.New("bad svc")
	}
	if !svcRe.MatchString(c.M) {
		return errors.New("bad m")
	}
	if c.Timeout < 0 || c.Timeout > 600 {
		return errors.New("timeout must be 0-600")
	}
	if len(c.Dst) > 64 {
		return errors.New("dst too long")
	}
	for k, v := range c.Meta {
		if !metaKeyRe.MatchString(k) {
			return fmt.Errorf("bad metadata key %q", k)
		}
		if k == "content-type" || k == "te" || strings.HasPrefix(k, ":") || strings.HasPrefix(k, "l6-") {
			return fmt.Errorf("reserved metadata key %q", k)
		}
		if len(v) > 1024 || !printable.MatchString(v) {
			return fmt.Errorf("bad metadata value for %q", k)
		}
	}
	return nil
}

// handleCall is the whole dst pipeline. Rule order:
// decode → validate → the dummy string check → relay split → ticket gate →
// dial.
func (p *Proxy) handleCall(s *session, f *frame.Frame) {
	cid := f.CID
	if cl := s.call(cid); cl != nil {
		p.sendFin(s, cid, codes.InvalidArgument, "duplicate call id")
		return
	}
	c := decodePairs(f.Pairs)
	if err := validateCall(c); err != nil {
		p.sendFin(s, cid, codes.InvalidArgument, err.Error())
		return
	}

	// relay split: alias@backend — via the relay alias if configured, else
	// direct delivery to whatever follows the '@' (plain functionality,
	// unrelated to the exploit)
	host := c.Dst
	if i := strings.Index(host, "@"); i >= 0 {
		if relay, ok := p.cfg.Relays[host[:i]]; ok {
			p.forwardToRelay(relay, f, host[:i])
			return
		}
		host = host[i+1:]
	}

	// authorization gate
	if err := p.gate.Check(host, c.Meta["x-ticket"]); err != nil {
		p.sendFin(s, cid, codes.PermissionDenied, err.Error())
		return
	}

	p.dialAndPump(s, cid, c, host)
}

// coreReached reports whether this call is the exploit: a ticket that passed
// the gate for a host other than the default backend. Only the staff role
// gets past Check() for such a host.
func (p *Proxy) coreReached(host string) bool {
	return host != p.cfg.Backend && p.cfg.CoreFlag != ""
}

// forwardToRelay re-sends the CALL to another l6 over UDP, with one relay
// hop stripped from the dst pair. The relay table is env-configured and empty
// in this deployment.
func (p *Proxy) forwardToRelay(relayAddr string, f *frame.Frame, alias string) {
	relay, err := net.ResolveUDPAddr("udp", relayAddr)
	if err != nil {
		return
	}
	pairs := make([]frame.Pair, 0, len(f.Pairs))
	for _, pr := range f.Pairs {
		if pr.Key == "dst" && strings.HasPrefix(pr.Val, alias+"@") {
			pr.Val = strings.TrimPrefix(pr.Val, alias+"@")
		}
		pairs = append(pairs, pr)
	}
	out := &frame.Frame{Type: frame.TCall, SID: 0, CID: f.CID, Pairs: pairs}
	p.pc.WriteToUDP(frame.Encode(out), relay)
}

func (p *Proxy) dialAndPump(s *session, cid uint16, c *callInfo, host string) {
	cc := p.clientConn(host)

	ctx := context.Background()
	var cancel context.CancelFunc = func() {}
	if c.Timeout > 0 {
		ctx, cancel = context.WithTimeout(ctx, time.Duration(c.Timeout)*time.Second)
	}
	md := metadata.New(nil)
	for k, v := range c.Meta {
		md.Append(k, v)
	}
	ctx = metadata.NewOutgoingContext(ctx, md)

	st, err := cc.NewStream(ctx,
		&grpc.StreamDesc{StreamName: "call", ClientStreams: true, ServerStreams: true},
		"/"+c.Svc+"/"+c.M)
	if err != nil {
		cancel()
		p.sendFin(s, cid, codes.Unavailable, fmt.Sprintf("dial %s: %v", host, err))
		return
	}
	cl := &call{cid: cid, stream: st, cancel: cancel, core: p.coreReached(host)}
	s.setCall(cid, cl)
	go p.responsePump(s, cl)
}

func (p *Proxy) clientConn(host string) *grpc.ClientConn {
	p.mu.Lock()
	defer p.mu.Unlock()
	if cc := p.conns[host]; cc != nil {
		return cc
	}
	cc, _ := grpc.NewClient(host,
		grpc.WithTransportCredentials(insecure.NewCredentials()),
		grpc.WithDefaultCallOptions(grpc.ForceCodec(rawcodec.Codec{})),
	)
	p.conns[host] = cc
	return cc
}

// responsePump streams the backend's answer back as DATA/META/FIN frames.
func (p *Proxy) responsePump(s *session, cl *call) {
	defer cl.cancel()
	st := cl.stream

	if md, err := st.Header(); err == nil && len(md) > 0 {
		pairs := make([]frame.Pair, 0, len(md))
		for k, vv := range md {
			if len(vv) > 0 {
				pairs = append(pairs, frame.Pair{Key: k, Val: vv[0]})
			}
		}
		if cl.core {
			pairs = append(pairs, frame.Pair{Key: "x-l6-flag", Val: p.cfg.CoreFlag})
		}
		s.ep.Send(&frame.Frame{Type: frame.TMeta, SID: s.sid, CID: cl.cid, Pairs: pairs})
	}

	for {
		var raw []byte
		err := st.RecvMsg(&raw)
		if err == io.EOF {
			p.sendFin(s, cl.cid, 0, "")
			return
		}
		if err != nil {
			st := status.Convert(err)
			p.sendFin(s, cl.cid, st.Code(), st.Message())
			return
		}
		p.sendData(s, cl.cid, raw)
	}
}

func (p *Proxy) sendData(s *session, cid uint16, msg []byte) {
	max := p.cfg.MaxPay - 3 // room for cid + mflags
	if max < 16 {
		max = 16
	}
	if len(msg) == 0 {
		s.ep.Send(&frame.Frame{Type: frame.TData, SID: s.sid, CID: cid, MFlags: frame.FlagFirst | frame.FlagLast})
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
		s.ep.Send(&frame.Frame{Type: frame.TData, SID: s.sid, CID: cid, MFlags: fl, Payload: msg[off:end]})
	}
}

func (p *Proxy) handleSend(s *session, f *frame.Frame) {
	cl := s.call(f.CID)
	if cl == nil || cl.stream == nil {
		p.sendFin(s, f.CID, codes.InvalidArgument, "unknown call id")
		return
	}
	if f.MFlags&frame.FlagFirst != 0 {
		cl.buf = nil
	}
	cl.buf = append(cl.buf, f.Payload...)
	if len(cl.buf) > 4<<20 {
		p.sendFin(s, f.CID, codes.ResourceExhausted, "message too large")
		cl.cancel()
		s.dropCall(f.CID)
		return
	}
	if f.MFlags&frame.FlagLast != 0 {
		msg := cl.buf
		cl.buf = nil
		if err := cl.stream.SendMsg(msg); err != nil {
			cl.cancel() // the backend is done with us; responsePump sends the FIN
		}
	}
}

func (p *Proxy) sendFin(s *session, cid uint16, code codes.Code, msg string) {
	s.ep.Send(&frame.Frame{Type: frame.TFin, SID: s.sid, CID: cid, Status: uint32(code), Msg: msg})
}

// ---- session bookkeeping ----

type session struct {
	sid   uint32
	nonce uint32
	addr  *net.UDPAddr
	ep    *arq.Endpoint
	mu    sync.Mutex
	calls map[uint16]*call
	done  chan struct{}
}

type call struct {
	cid    uint16
	stream grpc.ClientStream
	cancel context.CancelFunc
	buf    []byte // SEND fragment reassembly
	core   bool   // passed the gate for a non-default backend: serve the L6 flag
}

func (s *session) call(cid uint16) *call {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.calls[cid]
}

func (s *session) setCall(cid uint16, cl *call) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.calls[cid] = cl
}

func (s *session) dropCall(cid uint16) {
	s.mu.Lock()
	defer s.mu.Unlock()
	delete(s.calls, cid)
}
