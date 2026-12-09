package proxy

import (
	"context"
	"fmt"
	"math/rand"
	"net"
	"os"
	"strings"
	"testing"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/reflection"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"

	"ctfcup26/l6/dummy/dummypb"
	"ctfcup26/l6/internal/arq"
	"ctfcup26/l6/internal/client"
	"ctfcup26/l6/internal/frame"
	"ctfcup26/l6/internal/tunnel"
)

// startFakeDesk mimics the l5 desk's VALIDATE: tickets starting with
// "staff-" introspect as staff, everything else as visitor.
func startFakeDesk(t *testing.T) string {
	t.Helper()
	pc, err := net.ListenPacket("udp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	go func() {
		buf := make([]byte, 2048)
		for {
			n, from, err := pc.ReadFrom(buf)
			if err != nil {
				return
			}
			line := string(buf[:n])
			reply := "ERR invalid ticket: nope"
			if strings.HasPrefix(line, "VALIDATE ") {
				ticket := strings.TrimPrefix(line, "VALIDATE ")
				role := "visitor"
				if strings.HasPrefix(ticket, "staff-") {
					role = "staff"
				}
				reply = "OK active=true sub=alice role=" + role + " exp=9999999999"
			}
			pc.WriteTo([]byte(reply), from)
		}
	}()
	t.Cleanup(func() { pc.Close() })
	return pc.LocalAddr().String()
}

// startDummy runs a real dummy backend instance (echo + info + reflection).
func startDummy(t *testing.T, name string) string {
	t.Helper()
	lis, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	srv := grpc.NewServer()
	dummypb.RegisterEchoServer(srv, echoSrv{})
	dummypb.RegisterInfoServer(srv, infoSrv{name: name})
	reflection.Register(srv)
	go srv.Serve(lis)
	t.Cleanup(srv.Stop)
	return lis.Addr().String()
}

type echoSrv struct {
	dummypb.UnimplementedEchoServer
}

func (echoSrv) Echo(ctx context.Context, req *dummypb.EchoRequest) (*dummypb.EchoResponse, error) {
	return &dummypb.EchoResponse{Reply: "echo: " + req.GetText()}, nil
}

type infoSrv struct {
	dummypb.UnimplementedInfoServer
	name string
}

func (s infoSrv) Info(ctx context.Context, req *dummypb.InfoRequest) (*dummypb.InfoResponse, error) {
	return &dummypb.InfoResponse{Backend: s.name, Core: "l7:50051", Note: "core is restricted"}, nil
}

type rig struct {
	proxy    *Proxy
	proxyUDP string
	front    string // the connect client's local gRPC endpoint
	backend  string
}

// startRig wires desk + dummy + core + proxy + connect client.
func startRig(t *testing.T) *rig {
	t.Helper()
	return startRigWith(t, nil)
}

// startRigWith is startRig with the proxy's limits left to the test.
func startRigWith(t *testing.T, tune func(*Config)) *rig {
	t.Helper()
	desk := startFakeDesk(t)
	dummy := startDummy(t, "dummy")
	core := startDummy(t, "core-instance")
	t.Setenv("L6_TEST_CORE", core)

	cfg := Config{
		Listen:   "127.0.0.1:0",
		Backend:  dummy,
		DeskAddr: desk,
		CoreFlag: "ctfcup{layer6}",
	}
	if tune != nil {
		tune(&cfg)
	}
	p, err := New(cfg)
	if err != nil {
		t.Fatal(err)
	}
	if err := p.Listen("127.0.0.1:0"); err != nil {
		t.Fatal(err)
	}
	go p.Serve()
	t.Cleanup(func() {
		p.pc.Close() // unblocks Serve
	})

	srv, lis, err := client.NewServer(client.Options{
		ProxyAddr: p.Addr().String(),
		Listen:    "127.0.0.1:0",
		Dst:       "dummy@" + dummy, // tests override the baked backend dst
	})
	if err != nil {
		t.Fatal(err)
	}
	go srv.Serve(lis)
	t.Cleanup(srv.Stop)

	return &rig{proxy: p, proxyUDP: p.Addr().String(), front: lis.Addr().String(), backend: dummy}
}

// echoOn makes one Echo call on a session opened by hand, as a player's tool
// would that is not the connect client.
func echoOn(ts *tunnel.Session, backend, text string) error {
	pairs := []frame.Pair{
		{Key: "dst", Val: backend},
		{Key: "svc", Val: "dummy.Echo"},
		{Key: "m", Val: "Echo"},
		{Key: "x-ticket", Val: "visitor-1"},
	}
	cl := ts.Call(pairs)
	request, err := proto.Marshal(&dummypb.EchoRequest{Text: text})
	if err != nil {
		return err
	}
	cl.Send(request)
	cl.HalfClose()
	for {
		event, err := cl.Recv()
		if err != nil {
			return err
		}
		if event.Kind != "fin" {
			continue
		}
		if event.Status != 0 {
			return fmt.Errorf("fin %d: %s", event.Status, event.MsgStr)
		}
		return nil
	}
}

// dialSessions opens n sessions one after another and keeps each of them
// talking, so none of them looks abandoned.
func dialSessions(t *testing.T, r *rig, n int) []*tunnel.Session {
	t.Helper()
	sessions := make([]*tunnel.Session, n)
	for i := range sessions {
		ts, err := tunnel.Dial(r.proxyUDP)
		if err != nil {
			t.Fatalf("dial %d: %v", i, err)
		}
		t.Cleanup(ts.Close)
		if err := echoOn(ts, r.backend, "here"); err != nil {
			t.Fatalf("echo on session %d: %v", i, err)
		}
		sessions[i] = ts
	}
	return sessions
}

// TestFullTableOfLiveSessionsTurnsNewcomersAway: the table is one for all
// teams. Full of sessions that are still talking, it gives none of them up
// for a newcomer; he is refused at once instead of after the dial timeout.
func TestFullTableOfLiveSessionsTurnsNewcomersAway(t *testing.T) {
	r := startRigWith(t, func(c *Config) { c.MaxSessions = 3 })
	sessions := dialSessions(t, r, 3)

	started := time.Now()
	_, err := tunnel.Dial(r.proxyUDP)
	if err == nil || !strings.Contains(err.Error(), "busy") {
		t.Fatalf("want the refusal of a busy proxy, got %v", err)
	}
	if waited := time.Since(started); waited > 5*time.Second {
		t.Fatalf("the newcomer waited %s for its refusal", waited)
	}
	for i, ts := range sessions {
		if err := echoOn(ts, r.backend, "still here"); err != nil {
			t.Fatalf("the newcomer broke session %d: %v", i, err)
		}
	}
}

// TestFullTableDropsASessionThatWentSilent: a session whose BYE was lost on
// the radio is the one to make room; the sessions that are alive keep
// working.
func TestFullTableDropsASessionThatWentSilent(t *testing.T) {
	r := startRigWith(t, func(c *Config) {
		c.MaxSessions = 3
		c.EvictIdle = 300 * time.Millisecond
	})
	sessions := dialSessions(t, r, 3)
	time.Sleep(400 * time.Millisecond)

	newcomer, err := tunnel.Dial(r.proxyUDP)
	if err != nil {
		t.Fatalf("a table with room to make took no newcomer: %v", err)
	}
	t.Cleanup(newcomer.Close)
	if err := echoOn(newcomer, r.backend, "in"); err != nil {
		t.Fatalf("newcomer: %v", err)
	}
	if err := echoOn(sessions[1], r.backend, "alive"); err != nil {
		t.Fatalf("a live session was dropped instead of the silent one: %v", err)
	}
	if err := echoOn(sessions[0], r.backend, "gone"); err == nil {
		t.Fatal("the silent session is still served")
	}
}

func (r *rig) dial(t *testing.T) *grpc.ClientConn {
	t.Helper()
	cc, err := grpc.NewClient(r.front, grpc.WithTransportCredentials(insecure.NewCredentials()))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { cc.Close() })
	return cc
}

func TestEchoThroughTunnel(t *testing.T) {
	r := startRig(t)
	cc := r.dial(t)
	ec := dummypb.NewEchoClient(cc)

	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	ctx = metadata.AppendToOutgoingContext(ctx, "x-ticket", "visitor-1")

	resp, err := ec.Echo(ctx, &dummypb.EchoRequest{Text: "hi through the tunnel"})
	if err != nil {
		t.Fatalf("echo: %v", err)
	}
	if resp.Reply != "echo: hi through the tunnel" {
		t.Fatalf("echo reply: %q", resp.Reply)
	}
}

func TestGateRequiresTicket(t *testing.T) {
	r := startRig(t)
	cc := r.dial(t)
	ic := dummypb.NewInfoClient(cc)

	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	_, err := ic.Info(ctx, &dummypb.InfoRequest{})
	if err == nil {
		t.Fatal("call without ticket should fail")
	}
	if !strings.Contains(status.Convert(err).Message(), "ticket required") {
		t.Fatalf("want 'ticket required', got: %v", err)
	}
}

func TestGateVisitorRejectedAtCore(t *testing.T) {
	r := startRig(t)
	core := os.Getenv("L6_TEST_CORE")
	cc := r.dial(t)
	ic := dummypb.NewInfoClient(cc)

	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	ctx = metadata.AppendToOutgoingContext(ctx, "x-ticket", "visitor-1", "dst", core)

	_, err := ic.Info(ctx, &dummypb.InfoRequest{})
	if err == nil {
		t.Fatal("visitor at the core should be rejected")
	}
	if !strings.Contains(status.Convert(err).Message(), "visitor tickets are not valid at the core") {
		t.Fatalf("want the pointed error, got: %v", err)
	}
}

// THE BUG: the pre-dial check reads the FIRST dst pair, the dialer uses the
// last-wins decoded one. A dst supplied as gRPC metadata rides along as an
// extra pair — HTTP parameter pollution in our grammar.
func TestDstPollution(t *testing.T) {
	r := startRig(t)
	core := os.Getenv("L6_TEST_CORE")
	cc := r.dial(t)
	ic := dummypb.NewInfoClient(cc)

	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	ctx = metadata.AppendToOutgoingContext(ctx, "x-ticket", "staff-1", "dst", core)

	resp, err := ic.Info(ctx, &dummypb.InfoRequest{})
	if err != nil {
		t.Fatalf("polluted call: %v", err)
	}
	if resp.Backend != "core-instance" {
		t.Fatalf("call should have landed on the core instance, got %q", resp.Backend)
	}
}

// The relay form also slips past the check: "dummy" parks in the relay slot.
func TestDstPollutionRelayForm(t *testing.T) {
	r := startRig(t)
	core := os.Getenv("L6_TEST_CORE")
	cc := r.dial(t)
	ic := dummypb.NewInfoClient(cc)

	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	ctx = metadata.AppendToOutgoingContext(ctx, "x-ticket", "staff-1", "dst", "dummy@"+core)

	resp, err := ic.Info(ctx, &dummypb.InfoRequest{})
	if err != nil {
		t.Fatalf("relay-form call: %v", err)
	}
	if resp.Backend != "core-instance" {
		t.Fatalf("call should have landed on the core instance, got %q", resp.Backend)
	}
}

// No dst rule exists: a patched client (baked dst swapped for the core —
// simulated via Options.Dst) dials the core directly; the ticket gate is the
// only protection.
func TestPatchedClientDst(t *testing.T) {
	r := startRig(t)
	core := os.Getenv("L6_TEST_CORE")

	srv, lis, err := client.NewServer(client.Options{
		ProxyAddr: r.proxyUDP,
		Listen:    "127.0.0.1:0",
		Dst:       core, // the patched baked constant
	})
	if err != nil {
		t.Fatal(err)
	}
	go srv.Serve(lis)
	defer srv.Stop()

	cc, err := grpc.NewClient(lis.Addr().String(), grpc.WithTransportCredentials(insecure.NewCredentials()))
	if err != nil {
		t.Fatal(err)
	}
	defer cc.Close()
	ic := dummypb.NewInfoClient(cc)

	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	ctx = metadata.AppendToOutgoingContext(ctx, "x-ticket", "staff-1")

	resp, err := ic.Info(ctx, &dummypb.InfoRequest{})
	if err != nil {
		t.Fatalf("patched client: %v", err)
	}
	if resp.Backend != "core-instance" {
		t.Fatalf("patched dst should reach the core, got %q", resp.Backend)
	}
}

// Unknown relay aliases degrade to direct delivery; configured relays get
// the frame forwarded with one hop stripped.
func TestRelayForwarding(t *testing.T) {
	// a fake relay: a UDP listener that records the CALL frame it receives
	relayPC, err := net.ListenPacket("udp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer relayPC.Close()
	type rec struct {
		data []byte
		from *net.UDPAddr
	}
	got := make(chan rec, 4)
	go func() {
		buf := make([]byte, 1500)
		for {
			n, from, err := relayPC.ReadFrom(buf)
			if err != nil {
				return
			}
			got <- rec{append([]byte(nil), buf[:n]...), from.(*net.UDPAddr)}
		}
	}()

	desk := startFakeDesk(t)
	p, err := New(Config{
		Listen:   "127.0.0.1:0",
		Backend:  "dummy:50051",
		DeskAddr: desk,
		Relays:   map[string]string{"hop": relayPC.LocalAddr().String()},
	})
	if err != nil {
		t.Fatal(err)
	}
	if err := p.Listen("127.0.0.1:0"); err != nil {
		t.Fatal(err)
	}
	go p.Serve()
	defer p.pc.Close()

	ts, err := tunnel.Dial(p.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer ts.Close()
	ts.Call([]frame.Pair{
		{Key: "dst", Val: "hop@dummy:50051"},
		{Key: "svc", Val: "dummy.Info"},
		{Key: "m", Val: "Info"},
		{Key: "x-ticket", Val: "staff-1"},
	})

	select {
	case r := <-got:
		f, err := frame.Decode(r.data)
		if err != nil {
			t.Fatal(err)
		}
		if f.Type != frame.TCall {
			t.Fatalf("relay should see a CALL, got type 0x%02x", f.Type)
		}
		var dst string
		for _, pr := range f.Pairs {
			if pr.Key == "dst" {
				dst = pr.Val
			}
		}
		if dst != "dummy:50051" {
			t.Fatalf("relay should see the stripped dst, got %q", dst)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("relay never received the forwarded CALL")
	}
}

// The whole point of the ARQ: the tunnel keeps working through a lossy,
// reordering, delaying link (the in-process stand-in for tc netem on the Pi).
func TestTunnelThroughLossyRadio(t *testing.T) {
	desk := startFakeDesk(t)
	dummy := startDummy(t, "dummy")

	p, err := New(Config{
		Listen:   "127.0.0.1:0",
		Backend:  dummy,
		DeskAddr: desk,
	})
	if err != nil {
		t.Fatal(err)
	}
	if err := p.Listen("127.0.0.1:0"); err != nil {
		t.Fatal(err)
	}
	go p.Serve()
	defer p.pc.Close()

	// the radio: drops 10% of datagrams, delays and reorders the rest
	radio, err := net.ListenPacket("udp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer radio.Close()
	proxyAddr, _ := net.ResolveUDPAddr("udp", p.Addr().String())
	go func() {
		buf := make([]byte, 1500)
		// NAT: one client at a time (this test is sequential)
		var client *net.UDPAddr
		for {
			n, from, err := radio.ReadFrom(buf)
			if err != nil {
				return
			}
			data := append([]byte(nil), buf[:n]...)
			src := from.(*net.UDPAddr)
			if rand.Float64() < 0.1 {
				continue // radio drop
			}
			if src.Port != proxyAddr.Port || !src.IP.Equal(proxyAddr.IP) {
				client = src
				go func(data []byte) {
					time.Sleep(jitter())
					radio.WriteTo(data, proxyAddr)
				}(data)
			} else if client != nil {
				go func(data []byte, to *net.UDPAddr) {
					time.Sleep(jitter())
					radio.WriteTo(data, to)
				}(data, client)
			}
		}
	}()

	srv, lis, err := client.NewServer(client.Options{
		ProxyAddr: radio.LocalAddr().String(),
		Listen:    "127.0.0.1:0",
		Dst:       "dummy@" + dummy,
	})
	if err != nil {
		t.Fatal(err)
	}
	go srv.Serve(lis)
	defer srv.Stop()

	cc, err := grpc.NewClient(lis.Addr().String(), grpc.WithTransportCredentials(insecure.NewCredentials()))
	if err != nil {
		t.Fatal(err)
	}
	defer cc.Close()
	ec := dummypb.NewEchoClient(cc)

	ctx, cancel := context.WithTimeout(context.Background(), 60*time.Second)
	defer cancel()
	ctx = metadata.AppendToOutgoingContext(ctx, "x-ticket", "visitor-1")

	for i := 0; i < 5; i++ {
		resp, err := ec.Echo(ctx, &dummypb.EchoRequest{Text: "radio"})
		if err != nil {
			t.Fatalf("echo %d through the lossy radio: %v", i, err)
		}
		if resp.Reply != "echo: radio" {
			t.Fatalf("echo %d reply: %q", i, resp.Reply)
		}
	}
}

func jitter() time.Duration {
	return time.Duration(50+rand.Intn(80)) * time.Millisecond
}

func TestMain(m *testing.M) {
	// fast loss recovery under test conditions (production keeps the 1s
	// floor for the high-RTT radio)
	arq.SetRTOFloor(200 * time.Millisecond)
	os.Exit(m.Run())
}

func TestCoreFlagServedOnGateBypass(t *testing.T) {
	r := startRig(t)
	core := os.Getenv("L6_TEST_CORE")
	cc := r.dial(t)
	ic := dummypb.NewInfoClient(cc)

	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()
	ctx = metadata.AppendToOutgoingContext(ctx, "x-ticket", "staff-1", "dst", core)

	var hdr metadata.MD
	if _, err := ic.Info(ctx, &dummypb.InfoRequest{}, grpc.Header(&hdr)); err != nil {
		t.Fatalf("polluted call: %v", err)
	}
	if got := hdr.Get("x-l6-flag"); len(got) != 1 || got[0] != "ctfcup{layer6}" {
		t.Fatalf("want the L6 flag in response headers, got %v", got)
	}
}

func TestCoreFlagWithheldFromVisitorAndDefaultBackend(t *testing.T) {
	r := startRig(t)
	core := os.Getenv("L6_TEST_CORE")
	cc := r.dial(t)
	ic := dummypb.NewInfoClient(cc)

	ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer cancel()

	var hdr metadata.MD
	if _, err := ic.Info(metadata.AppendToOutgoingContext(ctx, "x-ticket", "staff-1"),
		&dummypb.InfoRequest{}, grpc.Header(&hdr)); err != nil {
		t.Fatalf("staff at default backend: %v", err)
	}
	if got := hdr.Get("x-l6-flag"); len(got) != 0 {
		t.Fatalf("staff at the default backend must not get the flag, got %v", got)
	}

	if _, err := ic.Info(metadata.AppendToOutgoingContext(ctx, "x-ticket", "visitor-1", "dst", core),
		&dummypb.InfoRequest{}, grpc.Header(&hdr)); err == nil {
		t.Fatal("visitor at the core should be rejected")
	}
	if got := hdr.Get("x-l6-flag"); len(got) != 0 {
		t.Fatalf("rejected visitor must not get the flag, got %v", got)
	}
}

// TestStrayControlIsNotAnswered: an ACK, PONG or BYE for a session that is
// gone must draw nothing back, or two peers trade ERR and ACK forever.
func TestStrayControlIsNotAnswered(t *testing.T) {
	r := startRig(t)
	pc, err := net.Dial("udp", r.proxyUDP)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { pc.Close() })
	for _, f := range []*frame.Frame{
		{Type: frame.TAck, SID: 0, Ack: 1},
		{Type: frame.TAck, SID: 1 << 30, Ack: 40},
		{Type: frame.TPong, SID: 1 << 30},
		{Type: frame.TBye, SID: 1 << 30},
	} {
		pc.Write(frame.Encode(f))
	}
	buf := make([]byte, 1500)
	pc.SetReadDeadline(time.Now().Add(300 * time.Millisecond))
	if n, err := pc.Read(buf); err == nil {
		t.Fatalf("answered stray control with %x", buf[:n])
	}
}

// TestByeClosesSession: BYE ends the session at once, so a later frame of
// it is a stranger's.
func TestByeClosesSession(t *testing.T) {
	r := startRig(t)
	pc, err := net.Dial("udp", r.proxyUDP)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { pc.Close() })
	buf := make([]byte, 1500)
	pc.SetReadDeadline(time.Now().Add(2 * time.Second))
	pc.Write(frame.Encode(&frame.Frame{
		Type: frame.THello, Seq: 0, MaxPay: 512, Window: 16, Nonce: 4242}))
	var sid uint32
	for sid == 0 {
		n, err := pc.Read(buf)
		if err != nil {
			t.Fatalf("no HELLO_ACK: %v", err)
		}
		if f, err := frame.Decode(buf[:n]); err == nil && f.Type == frame.THelloAck {
			sid = f.SID
		}
	}
	pc.Write(frame.Encode(&frame.Frame{Type: frame.TBye, SID: sid}))
	time.Sleep(200 * time.Millisecond) // the owner closes the session off its loop
	pc.SetReadDeadline(time.Now().Add(2 * time.Second))
	pc.Write(frame.Encode(&frame.Frame{Type: frame.TCall, SID: sid, Seq: 1, CID: 1}))
	n, err := pc.Read(buf)
	if err != nil {
		t.Fatalf("closed session still takes calls: %v", err)
	}
	if f, err := frame.Decode(buf[:n]); err != nil || f.Type != frame.TErr {
		t.Fatalf("want ERR for a call on a closed session, got %x", buf[:n])
	}
}
