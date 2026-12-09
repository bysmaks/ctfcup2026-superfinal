// Package rawcodec is a gRPC codec that passes raw bytes straight through.
//
// The l6 tunnel carries already-serialized protobuf message bytes (encoded by
// grpcurl & co on the player's machine); the proxy must hand them to the
// backend without re-encoding. Naming the codec "proto" keeps the wire
// content-type the canonical "application/grpc", so real gRPC servers
// unmarshal with their normal proto codec — the bytes are identical either
// way.
//
// Use it via grpc.WithDefaultCallOptions(grpc.ForceCodec(rawcodec.Codec{}))
// on the client and grpc.ForceServerCodec(rawcodec.Codec{}) on the local
// server. Do not import google.golang.org/grpc/encoding/proto anywhere that
// uses this — that would register the real codec and confuse readers.
package rawcodec

import "fmt"

type Codec struct{}

// Name is "proto": the wire content-type stays application/grpc and real
// gRPC peers unmarshal with their own proto codec.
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
	// the input buffer is reused by grpc-go after Unmarshal returns — copy
	b := make([]byte, len(data))
	copy(b, data)
	*p = b
	return nil
}
