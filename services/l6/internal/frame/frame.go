// Package frame is the l6 wire protocol codec.
//
// One UDP datagram = one frame. All integers big-endian.
//
//	0..1  magic   0x4C 0x36 ("L6")
//	2     ver     0x01
//	3     type    (see constants)
//	4     flags   (frame-specific)
//	5..8  sid     u32
//	9..12 seq     u32            (client→server only, ARQ)
//	then  type-specific body (lengths u16 unless noted)
//
// CALL bodies are one flat key=value list — frame fields (dst, svc, m,
// timeout) and user metadata (x-ticket, anything a grpcurl -H sends) share a
// single namespace.
package frame

import (
	"encoding/binary"
	"errors"
	"fmt"
)

const (
	MagicHi = 0x4C // 'L'
	MagicLo = 0x36 // '6'
	Ver     = 0x01
)

// Frame types.
const (
	THello   uint8 = 0x01 // C→S: open a session {maxpay u16, window u8, nonce u32}
	TCall    uint8 = 0x02 // C→S: start a call {cid u16, npairs u8, pairs}
	TSend    uint8 = 0x03 // C→S: message fragment {cid u16, mflags u8, payload}
	TEnd     uint8 = 0x04 // C→S: half-close {cid u16}
	TCancel  uint8 = 0x05 // C→S: cancel call {cid u16}
	TPing    uint8 = 0x06 // control: keepalive {nonce u32}
	TBye     uint8 = 0x07 // control: close session

	THelloAck uint8 = 0x81 // S→C: {maxpay u16, window u8}
	TData     uint8 = 0x83 // S→C: message fragment {cid u16, mflags u8, payload}
	TMeta     uint8 = 0x84 // S→C: response headers {cid u16, nhdr u8, pairs}
	TFin      uint8 = 0x85 // S→C: call finished {cid u16, grpc-status u32, msglen u8, msg}
	TPong     uint8 = 0x86 // control
	TErr      uint8 = 0x87 // control: session-level error {code u8, msglen u8, msg}
	TAck      uint8 = 0x88 // control: ARQ ack {ack u32, sack u32}
)

// Message flags (mflags on SEND/DATA).
const (
	FlagFirst uint8 = 0x01
	FlagLast  uint8 = 0x02
)

// IsControl reports whether a frame type bypasses sequencing (never
// retransmitted, never ACKed): ACK, PING, PONG, BYE, ERR.
func IsControl(t uint8) bool {
	switch t {
	case TAck, TPing, TPong, TBye, TErr:
		return true
	}
	return false
}

// Pair is one key=value entry of a CALL body or META body.
type Pair struct {
	Key string
	Val string
}

// Frame is a decoded wire frame. Only the fields relevant to Type are set.
type Frame struct {
	Type  uint8
	Flags uint8
	SID   uint32
	Seq   uint32

	// HELLO / HELLO_ACK
	MaxPay uint16
	Window uint8

	// CALL / SEND / DATA / END / CANCEL / META / FIN
	CID     uint16
	Pairs   []Pair // CALL and META
	MFlags  uint8
	Payload []byte // SEND and DATA
	Status  uint32 // FIN: grpc-status
	Msg     string // FIN and ERR

	// PING / PONG
	Nonce uint32

	// ACK
	Ack  uint32
	Sack uint32

	// ERR
	Code uint8
}

func be16(b []byte, v uint16) []byte { return binary.BigEndian.AppendUint16(b, v) }
func be32(b []byte, v uint32) []byte { return binary.BigEndian.AppendUint32(b, v) }

func appendPair(b []byte, p Pair) []byte {
	b = append(b, byte(len(p.Key)))
	b = append(b, p.Key...)
	b = be16(b, uint16(len(p.Val)))
	b = append(b, p.Val...)
	return b
}

func appendPairs(b []byte, pairs []Pair) ([]byte, error) {
	if len(pairs) > 255 {
		return nil, errors.New("too many pairs")
	}
	b = append(b, byte(len(pairs)))
	for _, p := range pairs {
		if len(p.Key) > 255 {
			return nil, fmt.Errorf("pair key too long: %q", p.Key)
		}
		if len(p.Val) > 65535 {
			return nil, fmt.Errorf("pair value too long: %q", p.Key)
		}
		b = appendPair(b, p)
	}
	return b, nil
}

// Encode serializes a frame (Seq must already be set for sequenced frames).
func Encode(f *Frame) []byte {
	var body []byte
	switch f.Type {
	case THello, THelloAck:
		body = be16(body, f.MaxPay)
		body = append(body, f.Window)
		if f.Type == THello {
			body = be32(body, f.Nonce)
		}
	case TCall:
		body = be16(body, f.CID)
		body, _ = appendPairs(body, f.Pairs) // pre-validated by callers
	case TSend, TData:
		body = be16(body, f.CID)
		body = append(body, f.MFlags)
		body = append(body, f.Payload...)
	case TEnd, TCancel:
		body = be16(body, f.CID)
	case TMeta:
		body = be16(body, f.CID)
		body, _ = appendPairs(body, f.Pairs)
	case TFin:
		body = be16(body, f.CID)
		body = be32(body, f.Status)
		if len(f.Msg) > 255 {
			f.Msg = f.Msg[:255]
		}
		body = append(body, byte(len(f.Msg)))
		body = append(body, f.Msg...)
	case TPing, TPong:
		body = be32(body, f.Nonce)
	case TAck:
		body = be32(body, f.Ack)
		body = be32(body, f.Sack)
	case TErr:
		body = append(body, f.Code)
		if len(f.Msg) > 255 {
			f.Msg = f.Msg[:255]
		}
		body = append(body, byte(len(f.Msg)))
		body = append(body, f.Msg...)
	case TBye:
		// no body
	}
	b := make([]byte, 0, 13+len(body))
	b = append(b, MagicHi, MagicLo, Ver, f.Type, f.Flags)
	b = be32(b, f.SID)
	b = be32(b, f.Seq)
	b = append(b, body...)
	return b
}

var errShort = errors.New("short frame")

// Decode parses a datagram into a frame.
func Decode(b []byte) (*Frame, error) {
	if len(b) < 13 {
		return nil, errShort
	}
	if b[0] != MagicHi || b[1] != MagicLo {
		return nil, errors.New("bad magic")
	}
	if b[2] != Ver {
		return nil, fmt.Errorf("bad version %d", b[2])
	}
	f := &Frame{Type: b[3], Flags: b[4], SID: binary.BigEndian.Uint32(b[5:9]), Seq: binary.BigEndian.Uint32(b[9:13])}
	body := b[13:]

	need := func(n int) error {
		if len(body) < n {
			return errShort
		}
		return nil
	}
	u16 := func() uint16 { v := binary.BigEndian.Uint16(body); body = body[2:]; return v }
	u32 := func() uint32 { v := binary.BigEndian.Uint32(body); body = body[4:]; return v }
	u8 := func() uint8 { v := body[0]; body = body[1:]; return v }
	str := func(n int) string { s := string(body[:n]); body = body[n:]; return s }

	switch f.Type {
	case THello:
		if err := need(7); err != nil {
			return nil, err
		}
		f.MaxPay = u16()
		f.Window = u8()
		f.Nonce = u32()
	case THelloAck:
		if err := need(3); err != nil {
			return nil, err
		}
		f.MaxPay = u16()
		f.Window = u8()
	case TCall, TMeta:
		if err := need(3); err != nil {
			return nil, err
		}
		f.CID = u16()
		n := int(u8())
		pairs := make([]Pair, 0, n)
		for i := 0; i < n; i++ {
			if err := need(1); err != nil {
				return nil, err
			}
			kl := int(u8())
			if err := need(kl); err != nil {
				return nil, err
			}
			k := str(kl)
			if err := need(2); err != nil {
				return nil, err
			}
			vl := int(u16())
			if err := need(vl); err != nil {
				return nil, err
			}
			pairs = append(pairs, Pair{Key: k, Val: str(vl)})
		}
		f.Pairs = pairs
	case TSend, TData:
		if err := need(3); err != nil {
			return nil, err
		}
		f.CID = u16()
		f.MFlags = u8()
		f.Payload = append([]byte(nil), body...) // copy: callers reuse read buffers
	case TEnd, TCancel:
		if err := need(2); err != nil {
			return nil, err
		}
		f.CID = u16()
	case TFin:
		if err := need(7); err != nil {
			return nil, err
		}
		f.CID = u16()
		f.Status = u32()
		ml := int(u8())
		if err := need(ml); err != nil {
			return nil, err
		}
		f.Msg = str(ml)
	case TPing, TPong:
		if err := need(4); err != nil {
			return nil, err
		}
		f.Nonce = u32()
	case TAck:
		if err := need(8); err != nil {
			return nil, err
		}
		f.Ack = u32()
		f.Sack = u32()
	case TErr:
		if err := need(2); err != nil {
			return nil, err
		}
		f.Code = u8()
		ml := int(u8())
		if err := need(ml); err != nil {
			return nil, err
		}
		f.Msg = str(ml)
	case TBye:
		// no body
	default:
		return nil, fmt.Errorf("unknown frame type 0x%02x", f.Type)
	}
	return f, nil
}
