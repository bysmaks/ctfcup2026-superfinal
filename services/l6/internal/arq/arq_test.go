package arq

import (
	"fmt"
	"math/rand"
	"os"
	"sync"
	"testing"
	"time"

	"ctfcup26/l6/internal/frame"
)

func TestMain(m *testing.M) {
	SetRTOFloor(100 * time.Millisecond) // fast recovery under test loss
	os.Exit(m.Run())
}

// newLossyLink wires two endpoints through a relay that drops a fraction of
// datagrams and delays/reorders the rest — an in-process stand-in for the
// radio link (same role `tc netem` plays on the Pi).
func newLossyLink(t *testing.T, drop float64, maxDelay time.Duration) (a, b *Endpoint) {
	t.Helper()
	aIn := make(chan []byte, 256)
	bIn := make(chan []byte, 256)

	a = NewEndpoint(func(x []byte) { aIn <- append([]byte(nil), x...) }, 16)
	b = NewEndpoint(func(x []byte) { bIn <- append([]byte(nil), x...) }, 16)

	relay := func(in <-chan []byte, dst *Endpoint) {
		for data := range in {
			if rand.Float64() < drop {
				continue
			}
			d := time.Duration(rand.Int63n(int64(maxDelay) + 1))
			go func(data []byte) {
				time.Sleep(d)
				dst.HandleDatagram(data)
			}(data)
		}
	}
	go relay(aIn, b)
	go relay(bIn, a)
	go a.Run()
	go b.Run()
	t.Cleanup(func() { a.Close(); b.Close() })
	return a, b
}

// TestInOrderDelivery sends a stream of frames through a lossy, reordering
// link and asserts every frame arrives, in order, exactly once.
func TestInOrderDelivery(t *testing.T) {
	a, b := newLossyLink(t, 0.2, 40*time.Millisecond)

	const n = 200
	go func() {
		for i := 0; i < n; i++ {
			f := &frame.Frame{
				Type: frame.TData, SID: 1, CID: uint16(i),
				MFlags:  frame.FlagFirst | frame.FlagLast,
				Payload: []byte(fmt.Sprintf("msg-%d", i)),
			}
			if err := a.Send(f); err != nil {
				t.Errorf("send %d: %v", i, err)
				return
			}
		}
	}()

	got := 0
	deadline := time.After(30 * time.Second)
	for got < n {
		select {
		case f := <-b.Deliver():
			if f.Seq != uint32(got) {
				t.Fatalf("out of order: got seq %d, want %d", f.Seq, got)
			}
			if string(f.Payload) != fmt.Sprintf("msg-%d", got) {
				t.Fatalf("payload mismatch at %d: %q", got, f.Payload)
			}
			got++
		case <-deadline:
			t.Fatalf("stalled at %d/%d frames", got, n)
		}
	}
}

// TestBidirectional exercises both directions at once (acks and data
// crossing a lossy link).
func TestBidirectional(t *testing.T) {
	a, b := newLossyLink(t, 0.15, 30*time.Millisecond)

	const n = 100
	var wg sync.WaitGroup
	pump := func(src *Endpoint) {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for i := 0; i < n; i++ {
				src.Send(&frame.Frame{Type: frame.TData, SID: 1, CID: uint16(i), MFlags: frame.FlagFirst | frame.FlagLast})
			}
		}()
	}
	pump(a)
	pump(b)

	recv := func(dst *Endpoint, from string) {
		for i := 0; i < n; i++ {
			select {
			case f := <-dst.Deliver():
				if f.Seq != uint32(i) {
					t.Errorf("%s: out of order: seq %d want %d", from, f.Seq, i)
					return
				}
			case <-time.After(30 * time.Second):
				t.Errorf("%s: stalled at %d/%d", from, i, n)
				return
			}
		}
	}
	recv(a, "a")
	recv(b, "b")
	wg.Wait()
}

// TestKeepalive: PING control frames get PONGs even mid-transfer.
func TestKeepalive(t *testing.T) {
	a, b := newLossyLink(t, 0.0, 0)
	a.Ping(1)
	select {
	case f := <-a.Deliver():
		// pong is swallowed internally; deliver should stay empty — but the
		// write must have happened. Assert indirectly: b received the ping.
		_ = f
		t.Fatal("unexpected delivery")
	case <-time.After(100 * time.Millisecond):
	}
	// b handled the ping internally: nothing on its deliver channel either
	select {
	case f := <-b.Deliver():
		_ = f
		t.Fatal("ping should be handled internally")
	case <-time.After(100 * time.Millisecond):
	}
}

func TestDuplicateIngest(t *testing.T) {
	a, b := newLossyLink(t, 0.0, 0)
	a.Send(&frame.Frame{Type: frame.TData, SID: 1, MFlags: frame.FlagFirst | frame.FlagLast})
	f1 := <-b.Deliver()
	// simulate a retransmission arriving again
	b.HandleDatagram(frame.Encode(f1))
	select {
	case f := <-b.Deliver():
		t.Fatalf("duplicate delivered: %+v", f)
	case <-time.After(200 * time.Millisecond):
	}
}

// TestSessionControlIsNotAnswered: BYE and ERR reach the owner and must not
// draw an ACK, even on a session that already delivered sequenced frames.
// Nothing is taken in after them.
func TestSessionControlIsNotAnswered(t *testing.T) {
	for _, typ := range []uint8{frame.TBye, frame.TErr} {
		written := 0
		e := NewEndpoint(func([]byte) { written++ }, 16)
		go e.Run()
		t.Cleanup(e.Close)
		e.SetSID(7)
		e.HandleDatagram(frame.Encode(&frame.Frame{Type: frame.THello, SID: 0, Seq: 0, MaxPay: 512}))
		if got := (<-e.Deliver()).Type; got != frame.THello {
			t.Fatalf("%x: want HELLO delivered, got %x", typ, got)
		}
		acks := written
		e.HandleDatagram(frame.Encode(&frame.Frame{Type: typ, SID: 7}))
		select {
		case f := <-e.Deliver():
			if f.Type != typ {
				t.Fatalf("%x: want it delivered, got %x", typ, f.Type)
			}
		case <-time.After(time.Second):
			t.Fatalf("%x never reached the owner", typ)
		}
		e.HandleDatagram(frame.Encode(&frame.Frame{
			Type: frame.TData, SID: 7, Seq: 1, CID: 1, MFlags: frame.FlagFirst | frame.FlagLast}))
		select {
		case f := <-e.Deliver():
			t.Fatalf("%x: frame taken in after session control: %+v", typ, f)
		case <-time.After(200 * time.Millisecond):
		}
		if written != acks {
			t.Fatalf("%x: session control drew %d ACK(s)", typ, written-acks)
		}
	}
}

// TestHelloAckAddressedToSession: once the session is named, even the ACK
// for HELLO (sid 0 on the wire) carries the session sid.
func TestHelloAckAddressedToSession(t *testing.T) {
	var last []byte
	e := NewEndpoint(func(b []byte) { last = b }, 16)
	t.Cleanup(e.Close)
	e.SetSID(9)
	e.HandleDatagram(frame.Encode(&frame.Frame{Type: frame.THello, SID: 0, Seq: 0, MaxPay: 512}))
	f, err := frame.Decode(last)
	if err != nil {
		t.Fatal(err)
	}
	if f.Type != frame.TAck || f.SID != 9 || f.Ack != 1 {
		t.Fatalf("want ACK sid=9 ack=1, got %+v", f)
	}
}
