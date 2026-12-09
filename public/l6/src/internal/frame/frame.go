package frame

import (
	"encoding/binary"
	"errors"
	"fmt"
)

const (
	MagicHi = 0x4C
	MagicLo = 0x36
	Ver     = 0x01
)

const (
	THello  uint8 = 0x01
	TCall   uint8 = 0x02
	TSend   uint8 = 0x03
	TEnd    uint8 = 0x04
	TCancel uint8 = 0x05
	TPing   uint8 = 0x06
	TBye    uint8 = 0x07

	THelloAck uint8 = 0x81
	TData     uint8 = 0x83
	TMeta     uint8 = 0x84
	TFin      uint8 = 0x85
	TPong     uint8 = 0x86
	TErr      uint8 = 0x87
	TAck      uint8 = 0x88
)

const (
	FlagFirst uint8 = 0x01
	FlagLast  uint8 = 0x02
)

func IsControl(t uint8) bool {
	switch t {
	case TAck, TPing, TPong, TBye, TErr:
		return true
	}
	return false
}

type Pair struct {
	Key string
	Val string
}

type Frame struct {
	Type  uint8
	Flags uint8
	SID   uint32
	Seq   uint32

	MaxPay uint16
	Window uint8

	CID     uint16
	Pairs   []Pair
	MFlags  uint8
	Payload []byte
	Status  uint32
	Msg     string

	Nonce uint32

	Ack  uint32
	Sack uint32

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
		body, _ = appendPairs(body, f.Pairs)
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

	}
	b := make([]byte, 0, 13+len(body))
	b = append(b, MagicHi, MagicLo, Ver, f.Type, f.Flags)
	b = be32(b, f.SID)
	b = be32(b, f.Seq)
	b = append(b, body...)
	return b
}

var errShort = errors.New("short frame")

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
		f.Payload = append([]byte(nil), body...)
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

	default:
		return nil, fmt.Errorf("unknown frame type 0x%02x", f.Type)
	}
	return f, nil
}
