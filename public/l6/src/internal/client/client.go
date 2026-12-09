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

const backendDst = "dummy:50051"

type Options struct {
	ProxyAddr  string
	Listen     string
	Ticket     string
	Dst        string
	SourcePort int
}

func (o *Options) fillDefaults() {
	if o.Listen == "" {
		o.Listen = "127.0.0.1:50051"
	}
	if o.Dst == "" {
		o.Dst = backendDst
	}
}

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

	go func() {
		for {
			var raw []byte
			if err := stream.RecvMsg(&raw); err != nil {

				cl.HalfClose()
				return
			}
			cl.Send(raw)
		}
	}()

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
			stream.SetHeader(md)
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
