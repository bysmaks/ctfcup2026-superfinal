// The dummy backend: a real gRPC server with reflection, standing in for
// the "service" players are supposed to reach. It tells anyone who asks
// that the real core runs elsewhere.
package main

import (
	"context"
	"log"
	"net"
	"os"

	"google.golang.org/grpc"
	"google.golang.org/grpc/reflection"

	"ctfcup26/l6/dummy/dummypb"
)

func envOr(key, def string) string {
	if v := os.Getenv(key); v != "" {
		return v
	}
	return def
}

type echoServer struct {
	dummypb.UnimplementedEchoServer
}

func (echoServer) Echo(ctx context.Context, req *dummypb.EchoRequest) (*dummypb.EchoResponse, error) {
	return &dummypb.EchoResponse{Reply: "echo: " + req.GetText()}, nil
}

type infoServer struct {
	dummypb.UnimplementedInfoServer
	backend string
	core    string
}

func (s infoServer) Info(ctx context.Context, req *dummypb.InfoRequest) (*dummypb.InfoResponse, error) {
	return &dummypb.InfoResponse{
		Backend: s.backend,
		Core:    s.core,
		Note:    "core is restricted",
	}, nil
}

func main() {
	listen := envOr("DUMMY_LISTEN", ":50051")
	name := envOr("DUMMY_NAME", "dummy")
	core := envOr("DUMMY_CORE", "l7:50051")

	lis, err := net.Listen("tcp", listen)
	if err != nil {
		log.Fatalf("dummy: %v", err)
	}
	srv := grpc.NewServer()
	dummypb.RegisterEchoServer(srv, echoServer{})
	dummypb.RegisterInfoServer(srv, infoServer{backend: name, core: core})
	reflection.Register(srv)

	log.Printf("dummy: you are talking to %q on %s (core at %s)", name, listen, core)
	if err := srv.Serve(lis); err != nil {
		log.Fatalf("dummy: %v", err)
	}
}
