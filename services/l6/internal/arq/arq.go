// Package arq implements the per-session reliability layer: every
// non-control frame is sequenced, acknowledged (cumulative + 32-slot sack
// bitmap) and retransmitted on timeout. Control frames (ACK, PING, PONG,
// BYE, ERR) bypass sequencing.
package arq

import (
	"errors"
	"sync"
	"sync/atomic"
	"time"

	"ctfcup26/l6/internal/frame"
)

var (
	// RTO floor: the radio link has a high RTT, spurious retransmits hurt.
	minRTO     = 1 * time.Second
	tickPeriod = 200 * time.Millisecond
)

// Endpoint is one side of a session's ARQ. The owner runs:
//   - a read loop: UDP datagrams → HandleDatagram
//   - a dispatch loop: frames from Deliver (BYE and ERR arrive here too)
//   - Run(): the retransmit ticker
type Endpoint struct {
	write     func(b []byte) // raw datagram writer (must be goroutine-safe)
	snd       *sender
	rcv       *receiver
	deliverCh chan *frame.Frame

	sid       atomic.Uint32 // names the session once it exists
	over      atomic.Bool   // BYE or ERR went to the owner: the session is done
	closeOnce sync.Once
	closed    chan struct{}

	lastActiveMu sync.Mutex
	lastActive   time.Time
}

func NewEndpoint(write func(b []byte), window int) *Endpoint {
	if window < 1 {
		window = 16
	}
	e := &Endpoint{
		write:  write,
		snd:    newSender(window),
		rcv:    newReceiver(),
		closed: make(chan struct{}),
	}
	e.deliverCh = e.rcv.deliver
	e.lastActive = time.Now()
	return e
}

// Deliver is the in-order stream of decoded frames (control frames included,
// except ACK/PING/PONG which are handled internally).
func (e *Endpoint) Deliver() <-chan *frame.Frame { return e.deliverCh }

func (e *Endpoint) Closed() <-chan struct{} { return e.closed }

// SetSID names the session: the ACKs sent from now on are addressed to it.
// HELLO itself still travels with sid 0, routed by nonce.
func (e *Endpoint) SetSID(sid uint32) { e.sid.Store(sid) }

// Outstanding is the number of sent frames still waiting for an ACK.
func (e *Endpoint) Outstanding() int {
	e.snd.mu.Lock()
	defer e.snd.mu.Unlock()
	return len(e.snd.out)
}

func (e *Endpoint) LastActive() time.Time {
	e.lastActiveMu.Lock()
	defer e.lastActiveMu.Unlock()
	return e.lastActive
}

// Close wakes blocked senders.
func (e *Endpoint) Close() {
	e.closeOnce.Do(func() {
		close(e.closed)
		e.snd.close()
	})
}

// Send queues a frame; sequenced frames consume a sequence number and may
// block while the window is full. Control frames (ACK/PING/PONG/BYE/ERR) go
// straight to the wire.
func (e *Endpoint) Send(f *frame.Frame) error {
	if frame.IsControl(f.Type) {
		e.write(frame.Encode(f))
		return nil
	}
	return e.snd.send(f, e.write)
}

// Ping sends a keepalive: the peer routes it by sid like any other frame.
func (e *Endpoint) Ping(sid uint32) {
	nonce := uint32(time.Now().UnixNano() & 0xffffffff)
	e.Send(&frame.Frame{Type: frame.TPing, SID: sid, Nonce: nonce})
}

// HandleDatagram feeds one received datagram into the endpoint.
func (e *Endpoint) HandleDatagram(data []byte) {
	f, err := frame.Decode(data)
	if err != nil || e.over.Load() {
		return // malformed datagram: drop (the sender will retransmit)
	}
	e.lastActiveMu.Lock()
	e.lastActive = time.Now()
	e.lastActiveMu.Unlock()

	switch f.Type {
	case frame.TAck:
		e.snd.onAck(f.Ack, f.Sack)
		return
	case frame.TPing:
		e.Send(&frame.Frame{Type: frame.TPong, SID: f.SID, Nonce: f.Nonce})
		return
	case frame.TPong:
		return
	case frame.TBye, frame.TErr:
		// session control carries no sequence number: it reaches the owner as
		// is and is never answered, or the peers would trade ERR and ACK.
		// Nothing follows it into the session.
		e.over.Store(true)
		select {
		case e.deliverCh <- f:
		case <-e.closed:
		}
		return
	}

	ack, sack := e.rcv.ingest(f, e.closed)
	e.Send(&frame.Frame{Type: frame.TAck, SID: e.ackSID(f.SID), Ack: ack, Sack: sack})
}

// ackSID is the sid an ACK for a frame is addressed to: the session's own
// once it is named, so the HELLO's ACK can be matched to the session too.
func (e *Endpoint) ackSID(frameSID uint32) uint32 {
	if sid := e.sid.Load(); sid != 0 {
		return sid
	}
	return frameSID
}

// Run drives retransmissions until the endpoint is closed.
func (e *Endpoint) Run() {
	t := time.NewTicker(tickPeriod)
	defer t.Stop()
	for {
		select {
		case <-e.closed:
			return
		case <-t.C:
			e.snd.tick(e.write)
		}
	}
}

// SetRTOFloor lowers the retransmit-timeout floor. Tests use it to keep
// loss recovery fast; production keeps the 1s floor for the high-RTT radio.
func SetRTOFloor(d time.Duration) {
	if d < 10*time.Millisecond {
		d = 10 * time.Millisecond
	}
	minRTO = d
}

// ---- sender ----

type pending struct {
	data     []byte
	deadline time.Time
	sentAt   time.Time
	txCount  int
}

type sender struct {
	mu     sync.Mutex
	cond   *sync.Cond
	window int
	next   uint32
	out    map[uint32]*pending
	srtt   time.Duration
	rttvar time.Duration
	closed bool
}

func newSender(window int) *sender {
	s := &sender{window: window, out: map[uint32]*pending{}}
	s.cond = sync.NewCond(&s.mu)
	return s
}

func (s *sender) rtoLocked() time.Duration {
	r := minRTO
	if s.srtt > 0 {
		r = s.srtt + 4*s.rttvar
		if r < minRTO {
			r = minRTO
		}
	}
	return r
}

func (s *sender) send(f *frame.Frame, write func([]byte)) error {
	s.mu.Lock()
	for len(s.out) >= s.window && !s.closed {
		s.cond.Wait()
	}
	if s.closed {
		s.mu.Unlock()
		return ErrClosed
	}
	f.Seq = s.next
	s.next++
	data := frame.Encode(f)
	s.out[f.Seq] = &pending{data: data, deadline: time.Now().Add(s.rtoLocked()), sentAt: time.Now()}
	s.mu.Unlock()
	write(data)
	return nil
}

func (s *sender) onAck(ack uint32, sack uint32) {
	s.mu.Lock()
	for seq := range s.out {
		if seq < ack {
			s.sampleRTTLocked(seq)
			delete(s.out, seq)
		}
	}
	for i := 0; i < 32; i++ {
		if sack&(1<<i) != 0 {
			seq := ack + 1 + uint32(i)
			if _, ok := s.out[seq]; ok {
				s.sampleRTTLocked(seq)
				delete(s.out, seq)
			}
		}
	}
	s.cond.Broadcast()
	s.mu.Unlock()
}

func (s *sender) sampleRTTLocked(seq uint32) {
	p := s.out[seq]
	if p == nil || p.txCount != 0 {
		return // only sample the first transmission (Karn's rule)
	}
	rtt := time.Since(p.sentAt)
	if s.srtt == 0 {
		s.srtt = rtt
		s.rttvar = rtt / 2
	} else {
		s.rttvar = (3*s.rttvar + abs(s.srtt-rtt)) / 4
		s.srtt = (7*s.srtt + rtt) / 8
	}
}

func abs(d time.Duration) time.Duration {
	if d < 0 {
		return -d
	}
	return d
}

func (s *sender) tick(write func([]byte)) {
	now := time.Now()
	s.mu.Lock()
	var resend [][]byte
	for _, p := range s.out {
		if now.After(p.deadline) {
			p.txCount++
			p.deadline = now.Add(s.rtoLocked())
			resend = append(resend, p.data)
		}
	}
	s.mu.Unlock()
	for _, d := range resend {
		write(d)
	}
}

func (s *sender) close() {
	s.mu.Lock()
	s.closed = true
	s.cond.Broadcast()
	s.mu.Unlock()
}

// ---- receiver ----

type receiver struct {
	mu      sync.Mutex
	next    uint32
	pending map[uint32]*frame.Frame
	deliver chan *frame.Frame
	sending sync.Mutex // one sender at a time keeps the order on the channel too
}

func newReceiver() *receiver {
	return &receiver{pending: map[uint32]*frame.Frame{}, deliver: make(chan *frame.Frame, 256)}
}

// ingest stores a sequenced frame and delivers in order. Delivery blocks
// while the consumer is slow — that backpressure is what stops the peer's
// window from running away. Returns the ack state: ack = next expected seq,
// sack = received bits for ack+1..ack+32.
//
// The owner feeds datagrams from one goroutine; if more than one does, the
// sending lock still keeps the channel in order.
func (r *receiver) ingest(f *frame.Frame, closed <-chan struct{}) (uint32, uint32) {
	r.sending.Lock()
	defer r.sending.Unlock()
	r.mu.Lock()
	if f.Seq >= r.next {
		r.pending[f.Seq] = f
	}
	r.mu.Unlock()

	// deliver the contiguous run starting at r.next
	for {
		r.mu.Lock()
		p, ok := r.pending[r.next]
		if !ok {
			ack := r.next
			var sack uint32
			for i := 0; i < 32; i++ {
				if _, ok := r.pending[ack+1+uint32(i)]; ok {
					sack |= 1 << i
				}
			}
			r.mu.Unlock()
			return ack, sack
		}
		delete(r.pending, r.next)
		want := r.next
		r.next++
		r.mu.Unlock()

		select {
		case r.deliver <- p:
		case <-closed:
			return want, 0
		}
	}
}

// ErrClosed is returned by Send after Close.
var ErrClosed = errors.New("arq: endpoint closed")
