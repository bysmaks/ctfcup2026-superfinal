package frame

import (
	"bytes"
	"math/rand"
	"testing"
)

func TestRoundtripAllTypes(t *testing.T) {
	frames := []*Frame{
		{Type: THello, SID: 1, MaxPay: 512, Window: 16},
		{Type: THelloAck, SID: 7, MaxPay: 512, Window: 16},
		{Type: TCall, SID: 7, CID: 3, Pairs: []Pair{
			{"dst", "dummy:50051"}, {"svc", "dummy.Echo"}, {"m", "Echo"},
			{"x-ticket", "abc.def.ghi"},
		}},
		{Type: TSend, SID: 7, CID: 3, MFlags: FlagFirst | FlagLast, Payload: []byte{0x0a, 0x02, 'h', 'i'}},
		{Type: TData, SID: 7, CID: 3, MFlags: FlagFirst, Payload: bytes.Repeat([]byte{'x'}, 300)},
		{Type: TEnd, SID: 7, CID: 3},
		{Type: TCancel, SID: 7, CID: 3},
		{Type: TMeta, SID: 7, CID: 3, Pairs: []Pair{{"content-type", "application/grpc"}}},
		{Type: TFin, SID: 7, CID: 3, Status: 7, Msg: "permission denied at the core"},
		{Type: TPing, Nonce: 12345},
		{Type: TPong, Nonce: 12345},
		{Type: TAck, SID: 7, Ack: 42, Sack: 0x81},
		{Type: TErr, Code: 2, Msg: "unknown session"},
		{Type: TBye, SID: 7},
	}
	for i, f := range frames {
		got, err := Decode(Encode(f))
		if err != nil {
			t.Fatalf("%d: decode: %v", i, err)
		}
		if got.Type != f.Type || got.Flags != f.Flags || got.SID != f.SID || got.Seq != f.Seq {
			t.Fatalf("%d: header mismatch: %+v vs %+v", i, got, f)
		}
		if got.CID != f.CID || got.MaxPay != f.MaxPay || got.Window != f.Window ||
			got.MFlags != f.MFlags || got.Status != f.Status || got.Msg != f.Msg ||
			got.Nonce != f.Nonce || got.Ack != f.Ack || got.Sack != f.Sack || got.Code != f.Code {
			t.Fatalf("%d: body scalar mismatch: %+v vs %+v", i, got, f)
		}
		if !bytes.Equal(got.Payload, f.Payload) {
			t.Fatalf("%d: payload mismatch", i)
		}
		if len(got.Pairs) != len(f.Pairs) {
			t.Fatalf("%d: pair count mismatch", i)
		}
		for j := range f.Pairs {
			if got.Pairs[j] != f.Pairs[j] {
				t.Fatalf("%d: pair %d mismatch: %+v vs %+v", i, j, got.Pairs[j], f.Pairs[j])
			}
		}
	}
}

func TestMaxPayPairRoundtrip(t *testing.T) {
	f := &Frame{Type: TCall, SID: 1, CID: 2, Pairs: []Pair{
		{"k", string(bytes.Repeat([]byte{'v'}, 65535))},
	}}
	if _, err := Decode(Encode(f)); err != nil {
		t.Fatal(err)
	}
}

func TestMalformedFrames(t *testing.T) {
	cases := [][]byte{
		nil,
		{},
		make([]byte, 5),
		make([]byte, 12),                     // header but no seq
		{0x4C, 0x36, 0x01, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // TCall, empty body
		{0x41, 0x41, 0x01, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // bad magic
		{0x4C, 0x36, 0x02, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // bad version
		{0x4C, 0x36, 0x01, 0x99, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // unknown type
		{0x4C, 0x36, 0x01, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // HELLO, short body
		{0x4C, 0x36, 0x01, 0x85, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // FIN, short
		// CALL claiming 3 pairs but carrying none
		{0x4C, 0x36, 0x01, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3},
	}
	for i, b := range cases {
		if _, err := Decode(b); err == nil {
			t.Fatalf("case %d: expected error", i)
		}
	}
}

func TestFuzzRandomBuffers(t *testing.T) {
	r := rand.New(rand.NewSource(1))
	for i := 0; i < 5000; i++ {
		b := make([]byte, r.Intn(64))
		r.Read(b)
		if r.Intn(2) == 0 && len(b) >= 4 {
			b[0], b[1], b[2] = MagicHi, MagicLo, Ver // force header-valid sometimes
			b[3] = uint8(r.Intn(10))                 // valid-ish types
		}
		Decode(b) // must never panic; errors fine
	}
}

func TestIsControl(t *testing.T) {
	for _, c := range []uint8{TAck, TPing, TPong, TBye, TErr} {
		if !IsControl(c) {
			t.Fatalf("0x%02x should be control", c)
		}
	}
	for _, s := range []uint8{THello, TCall, TSend, TEnd, TCancel, THelloAck, TData, TMeta, TFin} {
		if IsControl(s) {
			t.Fatalf("0x%02x should be sequenced", s)
		}
	}
}
