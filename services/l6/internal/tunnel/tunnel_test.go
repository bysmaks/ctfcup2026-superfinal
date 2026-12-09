package tunnel

import (
	"net"
	"strings"
	"sync"
	"testing"
	"time"

	"ctfcup26/l6/internal/frame"
)

// fakeProxy is the UDP side of the process: HELLO mints a sid, every frame
// lands on seen for the test to inspect.
type fakeProxy struct {
	mu     sync.Mutex
	pc     *net.UDPConn
	client *net.UDPAddr
	ports  map[int]bool // source ports the sessions came from
	next   uint32
	auto   bool // answer HELLO with HELLO_ACK by itself
	refuse bool // answer HELLO with ERR, as a busy proxy does

	seen chan *frame.Frame
}

func startFakeProxy(t *testing.T) *fakeProxy {
	t.Helper()
	SetSourcePort(0)
	t.Cleanup(func() { shared.drop() })
	pc, err := net.ListenPacket("udp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	fp := &fakeProxy{pc: pc.(*net.UDPConn), ports: map[int]bool{}, auto: true, seen: make(chan *frame.Frame, 256)}
	go func() {
		buf := make([]byte, 1500)
		for {
			n, from, err := fp.pc.ReadFromUDP(buf)
			if err != nil {
				return
			}
			f, err := frame.Decode(buf[:n])
			if err != nil {
				continue
			}
			fp.seen <- f
			if f.Type != frame.THello {
				continue
			}
			fp.mu.Lock()
			fp.client = from
			fp.ports[from.Port] = true
			fp.next++
			answer := fp.auto
			refuse := fp.refuse
			fp.mu.Unlock()
			if refuse {
				fp.reply(&frame.Frame{Type: frame.TErr, SID: 0, Code: 2, Msg: "proxy busy"})
			}
			if answer {
				fp.reply(&frame.Frame{Type: frame.TAck, SID: fp.next, Ack: 1})
				fp.reply(&frame.Frame{Type: frame.THelloAck, SID: fp.next, Seq: 0, MaxPay: 512, Window: 16})
			}
		}
	}()
	t.Cleanup(func() { fp.pc.Close() })
	return fp
}

// reply sends a frame to the client the way the proxy does.
func (fp *fakeProxy) reply(f *frame.Frame) {
	fp.mu.Lock()
	defer fp.mu.Unlock()
	fp.pc.WriteToUDP(frame.Encode(f), fp.client)
}

func (fp *fakeProxy) hello(t *testing.T) *Session {
	t.Helper()
	s, err := Dial(fp.pc.LocalAddr().String())
	if err != nil {
		t.Fatalf("dial: %v", err)
	}
	t.Cleanup(s.Close)
	return s
}

// TestAckOutpacingHelloAckIsKept: the proxy ACKs the HELLO before its
// HELLO_ACK can arrive. That ACK must still land.
func TestAckOutpacingHelloAckIsKept(t *testing.T) {
	fp := startFakeProxy(t)
	s := fp.hello(t)
	if got := s.sid.Load(); got != 1 {
		t.Fatalf("sid %d, want 1", got)
	}
	deadline := time.Now().Add(300 * time.Millisecond)
	for s.ep.Outstanding() != 0 && time.Now().Before(deadline) {
		time.Sleep(5 * time.Millisecond)
	}
	if n := s.ep.Outstanding(); n != 0 {
		t.Fatalf("HELLO left unacked: %d outstanding", n)
	}
}

// TestSessionsShareOneSourcePort: every session of the process leaves from
// the port of the first one. The l4 filter keeps its state by it.
func TestSessionsShareOneSourcePort(t *testing.T) {
	fp := startFakeProxy(t)
	s1, s2 := fp.hello(t), fp.hello(t)
	if s1.sid.Load() != 1 || s2.sid.Load() != 2 {
		t.Fatalf("sids %d, %d: HELLO_ACKs must go in HELLO order", s1.sid.Load(), s2.sid.Load())
	}
	fp.mu.Lock()
	defer fp.mu.Unlock()
	if len(fp.ports) != 1 {
		t.Fatalf("sessions came from ports %v, want one", fp.ports)
	}
}

// TestPinnedSourcePort: a chosen port is the one every session leaves from.
func TestPinnedSourcePort(t *testing.T) {
	probe, err := net.ListenPacket("udp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	port := probe.LocalAddr().(*net.UDPAddr).Port
	probe.Close()
	t.Cleanup(func() { SetSourcePort(0) })

	fp := startFakeProxy(t)
	SetSourcePort(port)
	fp.hello(t)
	if LocalPort() != port {
		t.Fatalf("source port %d, want the pinned %d", LocalPort(), port)
	}
}

// TestForeignFramesIgnored: a late frame of another session reaches our
// socket. It must not finish our call.
func TestForeignFramesIgnored(t *testing.T) {
	fp := startFakeProxy(t)
	s := fp.hello(t)
	cl := s.Call(nil)
	fp.reply(&frame.Frame{Type: frame.TFin, SID: s.sid.Load() + 1, Seq: 1, CID: 1, Status: 7})
	select {
	case f := <-cl.frames:
		t.Fatalf("foreign frame delivered: %+v", f)
	case <-time.After(300 * time.Millisecond):
	}
	fp.reply(&frame.Frame{Type: frame.TFin, SID: s.sid.Load(), Seq: 1, CID: 1, Status: 7})
	select {
	case f := <-cl.frames:
		if f.Status != 7 {
			t.Fatalf("own FIN: %+v", f)
		}
	case <-time.After(2 * time.Second):
		t.Fatal("own FIN never delivered")
	}
}

// TestLateHelloAckIsNotTheirs: the proxy retransmits the HELLO_ACK of a
// closed session. It must not name the session that is dialing right now.
func TestLateHelloAckIsNotTheirs(t *testing.T) {
	fp := startFakeProxy(t)
	fp.hello(t).Close()
	fp.mu.Lock()
	fp.auto = false
	fp.mu.Unlock()

	dialed := make(chan *Session, 1)
	go func() {
		s, err := Dial(fp.pc.LocalAddr().String())
		if err == nil {
			dialed <- s
		}
	}()
	deadline := time.Now().Add(2 * time.Second)
	for pendingSessions() == 0 && time.Now().Before(deadline) {
		time.Sleep(5 * time.Millisecond)
	}
	fp.reply(&frame.Frame{Type: frame.THelloAck, SID: 1, MaxPay: 512, Window: 16})
	select {
	case s := <-dialed:
		t.Fatalf("a late HELLO_ACK named the new session: sid %d", s.sid.Load())
	case <-time.After(300 * time.Millisecond):
	}
	fp.reply(&frame.Frame{Type: frame.THelloAck, SID: 2, Seq: 0, MaxPay: 512, Window: 16})
	select {
	case s := <-dialed:
		if s.sid.Load() != 2 {
			t.Fatalf("sid %d, want 2", s.sid.Load())
		}
		s.Close()
	case <-time.After(2 * time.Second):
		t.Fatal("the real HELLO_ACK never named the session")
	}
}

func pendingSessions() int {
	shared.Lock()
	defer shared.Unlock()
	return len(shared.pending)
}

// TestKeepaliveNamesTheSession: a PING that travels with sid 0 is a
// stranger to the proxy, which answers ERR and the session dies.
func TestKeepaliveNamesTheSession(t *testing.T) {
	keepaliveEvery.Store(int64(20 * time.Millisecond))
	t.Cleanup(func() { keepaliveEvery.Store(int64(5 * time.Second)) })
	fp := startFakeProxy(t)
	s := fp.hello(t)
	deadline := time.After(2 * time.Second)
	for {
		select {
		case f := <-fp.seen:
			if f.Type != frame.TPing {
				continue
			}
			if f.SID == 0 || f.SID != s.sid.Load() {
				t.Fatalf("ping sid %d, want %d", f.SID, s.sid.Load())
			}
			return
		case <-deadline:
			t.Fatal("no keepalive ping arrived")
		}
	}
}

// TestByeGoesOutThreeTimes: the ARQ does not retransmit BYE, and a lost one
// keeps the session at the proxy until it times out. Close sends it so that
// a single loss on the radio does not leave the session behind.
func TestByeGoesOutThreeTimes(t *testing.T) {
	fp := startFakeProxy(t)
	fp.hello(t).Close()
	deadline := time.After(2 * time.Second)
	for byes := 0; byes < 3; {
		select {
		case f := <-fp.seen:
			if f.Type == frame.TBye {
				byes++
			}
		case <-deadline:
			t.Fatalf("sent %d BYE frames, want 3", byes)
		}
	}
}

// TestRefusedHelloIsNamedAtOnce: a busy proxy answers the HELLO with ERR. The
// caller gets that reason right away rather than a dial timeout.
func TestRefusedHelloIsNamedAtOnce(t *testing.T) {
	fp := startFakeProxy(t)
	fp.mu.Lock()
	fp.refuse = true
	fp.mu.Unlock()
	started := time.Now()
	_, err := Dial(fp.pc.LocalAddr().String())
	if err == nil || !strings.Contains(err.Error(), "proxy busy") {
		t.Fatalf("want the proxy's reason, got %v", err)
	}
	if waited := time.Since(started); waited > 3*time.Second {
		t.Fatalf("the refusal took %s to arrive", waited)
	}
}
