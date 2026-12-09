// l6 is... no — this is l5: the session desk.
//
// The l5 desk is a small, real-looking IdP that speaks a text protocol over
// UDP. One datagram in, one datagram out. It issues JWT-like tickets and
// answers introspection queries for the l6 gate.
package main

import (
	"log"
	"os"

	"ctfcup26/l5/internal/desk"
)

func envOr(key, def string) string {
	if v := os.Getenv(key); v != "" {
		return v
	}
	return def
}

func main() {
	flag := os.Getenv("FLAG_L5")
	if flag == "" {
		log.Fatal("l5: FLAG_L5 is not set")
	}
	addr := envOr("L5_LISTEN", ":7777")
	d, err := desk.New(desk.Config{
		Flag:       flag,
		CoreHint:   envOr("L5_CORE_HINT", "l7:50051"),
		KidCurrent: envOr("L5_KID_CURRENT", "desk-26a"),
		KidRetired: envOr("L5_KID_RETIRED", "desk-25f"),
		KeyCurrent: []byte(os.Getenv("L5_KEY_CURRENT")),
		KeyRetired: []byte(os.Getenv("L5_KEY_RETIRED")),
	})
	if err != nil {
		log.Fatalf("l5: %v", err)
	}
	log.Printf("l5 desk listening on %s (udp)", addr)
	if err := d.Serve(addr); err != nil {
		log.Fatalf("l5: %v", err)
	}
}
