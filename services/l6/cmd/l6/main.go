package main

import (
	"flag"
	"fmt"
	"log"
	"net"
	"os"
	"strconv"
	"strings"
	"time"

	"ctfcup26/l6/internal/client"
	"ctfcup26/l6/internal/proxy"
)

func envOr(key, def string) string {
	if v := os.Getenv(key); v != "" {
		return v
	}
	return def
}

func envInt(key string, def int) int {
	n, err := strconv.Atoi(os.Getenv(key))
	if err != nil {
		return def
	}
	return n
}

// runProxy runs the translation proxy (the docker side).
func runProxy(args []string) error {
	fs := flag.NewFlagSet("proxy", flag.ExitOnError)
	listen := fs.String("listen", envOr("L6_LISTEN", ":7778"), "UDP listen address")
	backend := fs.String("backend", envOr("L6_BACKEND", "dummy:50051"), "the allowed backend")
	desk := fs.String("desk", envOr("L6_DESK", "l5:7777"), "l5 desk address (ticket gate)")
	coreFlag := fs.String("core-flag", envOr("FLAG_L6", ""), "served in response headers once a staff call passes the gate for the core")
	maxpay := fs.Int("maxpay", 0, "payload bytes per frame (0 = 512; set from the radio MTU)")
	relays := fs.String("relays", envOr("L6_RELAYS", ""), "relay table: alias=udp/host:port,comma-separated")
	maxsessions := fs.Int("maxsessions", 0, "sessions kept at once, over all teams (0 = "+strconv.Itoa(proxy.DefaultMaxSessions)+")")
	fs.Parse(args)

	var relayMap map[string]string
	if *relays != "" {
		relayMap = map[string]string{}
		for _, kv := range strings.Split(*relays, ",") {
			parts := strings.SplitN(strings.TrimSpace(kv), "=", 2)
			if len(parts) == 2 {
				relayMap[parts[0]] = parts[1]
			}
		}
	}

	cfg := proxy.Config{
		Listen:      *listen,
		Backend:     *backend,
		DeskAddr:    *desk,
		CoreFlag:    *coreFlag,
		MaxPay:      *maxpay,
		Relays:      relayMap,
		IdleTimeout: 60 * time.Second,
		MaxSessions: *maxsessions,
	}
	if cfg.MaxPay == 0 {
		cfg.MaxPay = 512
	}
	p, err := proxy.New(cfg)
	if err != nil {
		return err
	}
	if err := p.Listen(cfg.Listen); err != nil {
		return err
	}
	log.Printf("l6 proxy listening on %s (udp), backend %s, desk %s, relays %v, sessions %d",
		p.Addr(), cfg.Backend, cfg.DeskAddr, relayMap, cfg.MaxSessions)
	return p.Serve()
}

// runConnect runs the player-side client: a local gRPC front-end.
func runConnect(args []string) error {
	fs := flag.NewFlagSet("connect", flag.ExitOnError)
	listen := fs.String("listen", envOr("L6_CONNECT_LISTEN", "127.0.0.1:50051"), "local gRPC listen address")
	ticket := fs.String("ticket", envOr("L6_TICKET", ""), "x-ticket metadata for every call")
	sport := fs.Int("sport", envInt("L6_SPORT", 0),
		"local UDP source port for every call: the l4 filter keeps its state per source port (0 = one port for this process)")

	// tolerate "connect <addr> [flags]": move a leading positional to the end
	if len(args) > 0 && !strings.HasPrefix(args[0], "-") {
		args = append(args[1:], args[0])
	}
	fs.Parse(args)
	if fs.NArg() != 1 {
		return fmt.Errorf("usage: l6 connect <proxy-udp-addr> [--listen addr] [--ticket t]")
	}
	proxyAddr, err := net.ResolveUDPAddr("udp", fs.Arg(0))
	if err != nil {
		return err
	}
	if *sport != 0 {
		log.Printf("l6 connect: source port %d", *sport)
	}
	log.Printf("l6 connect: tunnel ready — grpc clients on %s, proxy %s",
		*listen, proxyAddr)
	return client.Run(client.Options{
		ProxyAddr:  proxyAddr.String(),
		Listen:     *listen,
		Ticket:     *ticket,
		SourcePort: *sport,
	})
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: l6 proxy [flags] | l6 connect <proxy-udp-addr> [flags]")
		os.Exit(2)
	}
	switch os.Args[1] {
	case "proxy":
		if err := runProxy(os.Args[2:]); err != nil {
			log.Fatalf("l6 proxy: %v", err)
		}
	case "connect":
		if err := runConnect(os.Args[2:]); err != nil {
			log.Fatalf("l6 connect: %v", err)
		}
	default:
		fmt.Fprintln(os.Stderr, "usage: l6 proxy [flags] | l6 connect <proxy-udp-addr> [flags]")
		os.Exit(2)
	}
}
