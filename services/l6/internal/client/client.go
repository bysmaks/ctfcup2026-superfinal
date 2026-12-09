// Package client is `l6 connect`: a local gRPC server that turns any gRPC
// call into l6 frames toward the proxy. grpcurl & co work against it
// unmodified, reflection included — reflection is just a call like any
// other.
package client

import (
	"errors"
	"net"
	"strconv"
	"strings"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/status"

	"ctfcup26/l6/internal/frame"
	"ctfcup26/l6/internal/rawcodec"
	"ctfcup26/l6/internal/tunnel"
)

// backendDst is the address every call is addressed to, baked into the
// client. The proxy is the one that decides whether that's allowed.
const backendDst = "dummy:50051"

type Options struct {
	ProxyAddr  string
	Listen     string // local gRPC endpoint
	Ticket     string // optional: x-ticket for every call
	Dst        string // override for the baked dst (tests only)
	SourcePort int    // local UDP source port for every call; 0 picks one per process
}

func (o *Options) fillDefaults() {
	if o.Listen == "" {
		o.Listen = "127.0.0.1:50051"
	}
	if o.Dst == "" {
		o.Dst = backendDst
	}
}

// NewServer builds the local gRPC front-end on opts.Listen (supports
// :0) and returns it with its listener, unstarted.
func NewServer(opts Options) (*grpc.Server, net.Listener, error) {
	opts.fillDefaults()
	lis, err := net.Listen("tcp", opts.Listen)
	if err != nil {
		return nil, nil, err
	}
	c := &connect{opts: opts}
	srv := grpc.NewServer(
		grpc.ForceServerCodec(rawcodec.Codec{}),
		grpc.UnknownServiceHandler(c.unknownHandler),
	)
	return srv, lis, nil
}

// Run serves the local gRPC endpoint until the listener fails.
func Run(opts Options) error {
	opts.fillDefaults()
	tunnel.SetSourcePort(opts.SourcePort)
	srv, lis, err := NewServer(opts)
	if err != nil {
		return err
	}
	return srv.Serve(lis)
}

type connect struct {
	opts Options
}

// unknownHandler forwards EVERY gRPC stream (known services do not exist on
// this front-end) through a fresh tunnel session: HELLO, CALL, SENDs, END.
func (c *connect) unknownHandler(srv interface{}, stream grpc.ServerStream) error {
	fullMethod, ok := grpc.MethodFromServerStream(stream)
	if !ok {
		return status.Error(codes.Internal, "no method on stream")
	}
	svc, m, err := splitMethod(fullMethod)
	if err != nil {
		return status.Error(codes.Unimplemented, err.Error())
	}

	ts, err := tunnel.Dial(c.opts.ProxyAddr)
	if err != nil {
		return status.Error(codes.Unavailable, "tunnel: "+err.Error())
	}
	defer ts.Close()

	// CALL pairs: dst, svc, m, timeout — then all incoming metadata, so
	// grpcurl -H headers ride along as pairs.
	pairs := []frame.Pair{
		{Key: "dst", Val: c.opts.Dst},
		{Key: "svc", Val: svc},
		{Key: "m", Val: m},
	}
	if dl, ok := stream.Context().Deadline(); ok {
		secs := int(time.Until(dl).Seconds())
		if secs > 0 {
			if secs > 600 {
				secs = 600
			}
			pairs = append(pairs, frame.Pair{Key: "timeout", Val: strconv.Itoa(secs)})
		}
	}
	if c.opts.Ticket != "" {
		pairs = append(pairs, frame.Pair{Key: "x-ticket", Val: c.opts.Ticket})
	}
	if md, ok := metadata.FromIncomingContext(stream.Context()); ok {
		for k, vv := range md {
			// transport-level headers (:authority, content-type, te) are ours
			// to build on the proxy side — don't forward them as pairs
			if strings.HasPrefix(k, ":") || k == "content-type" || k == "te" {
				continue
			}
			if len(k) > 32 || len(vv) == 0 || len(vv[0]) > 1024 {
				continue
			}
			pairs = append(pairs, frame.Pair{Key: k, Val: vv[0]})
		}
	}

	cl := ts.Call(pairs)

	// client → tunnel: each gRPC message becomes SEND frames; EOF → END
	go func() {
		for {
			var raw []byte
			if err := stream.RecvMsg(&raw); err != nil {
				// io.EOF is the clean half-close; anything else also ends
				// our sending side
				cl.HalfClose()
				return
			}
			cl.Send(raw)
		}
	}()

	// tunnel → client
	for {
		ev, err := cl.Recv()
		if err != nil {
			return status.Error(codes.Unavailable, "tunnel: "+err.Error())
		}
		switch ev.Kind {
		case "headers":
			md := metadata.Pairs()
			for _, pr := range ev.Pairs {
				md.Append(pr.Key, pr.Val)
			}
			stream.SetHeader(md) // best effort
		case "data":
			if err := stream.SendMsg(ev.Msg); err != nil {
				cl.Cancel()
				return err
			}
		case "fin":
			if ev.Status == 0 {
				return nil
			}
			return status.Error(codes.Code(ev.Status), ev.MsgStr)
		}
	}
}

func splitMethod(full string) (svc, m string, err error) {
	s := strings.TrimPrefix(full, "/")
	i := strings.LastIndex(s, "/")
	if i < 1 || i == len(s)-1 {
		return "", "", errors.New("bad method: " + full)
	}
	return s[:i], s[i+1:], nil
}
