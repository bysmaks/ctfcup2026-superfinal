package rawcodec

import "fmt"

type Codec struct{}

func (Codec) Name() string { return "proto" }

func (Codec) Marshal(v any) ([]byte, error) {
	b, ok := v.([]byte)
	if !ok {
		return nil, fmt.Errorf("rawcodec: marshal expects []byte, got %T", v)
	}
	return b, nil
}

func (Codec) Unmarshal(data []byte, v any) error {
	p, ok := v.(*[]byte)
	if !ok {
		return fmt.Errorf("rawcodec: unmarshal expects *[]byte, got %T", v)
	}

	b := make([]byte, len(data))
	copy(b, data)
	*p = b
	return nil
}
