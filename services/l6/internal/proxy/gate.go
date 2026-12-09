package proxy

import (
	"errors"
	"net"
	"strings"
	"sync"
	"time"
)

// Gate is the authorization point for the core: every CALL must carry the
// caller's l5 ticket as x-ticket metadata, and the proxy only forwards if
// the desk's introspection (VALIDATE) approves. Policy: any active ticket is
// enough for the dummy; anything else (the core) requires role=staff.
type Gate struct {
	deskAddr string
	backend  string
	cacheTTL time.Duration
	sock     net.Conn
	mu       sync.Mutex
	cache    map[string]gateEntry
}

type gateEntry struct {
	role string
	ok   bool
	at   time.Time
}

func NewGate(deskAddr, backend string, cacheTTL time.Duration) *Gate {
	sock, _ := net.Dial("udp", deskAddr)
	return &Gate{
		deskAddr: deskAddr,
		backend:  backend,
		cacheTTL: cacheTTL,
		sock:     sock,
		cache:    map[string]gateEntry{},
	}
}

// Check authorizes one call to the given effective backend host.
func (g *Gate) Check(host string, ticket string) error {
	if ticket == "" {
		return errors.New("ticket required (x-ticket)")
	}
	entry, err := g.introspect(ticket)
	if err != nil {
		return err // auth desk unreachable: fail closed
	}
	if !entry.ok {
		return errors.New("invalid ticket")
	}
	if host != g.backend && entry.role != "staff" {
		return errors.New("visitor tickets are not valid at the core")
	}
	return nil
}

func (g *Gate) introspect(ticket string) (gateEntry, error) {
	g.mu.Lock()
	if e, ok := g.cache[ticket]; ok && time.Since(e.at) < g.cacheTTL {
		g.mu.Unlock()
		return e, nil
	}
	g.mu.Unlock()

	entry := g.askDesk(ticket)

	g.mu.Lock()
	g.cache[ticket] = entry
	g.mu.Unlock()
	return entry, nil
}

// askDesk sends VALIDATE <ticket> to the desk over UDP, with retries.
func (g *Gate) askDesk(ticket string) gateEntry {
	req := "VALIDATE " + ticket
	for i := 0; i < 3; i++ {
		g.sock.Write([]byte(req))
		g.sock.SetReadDeadline(time.Now().Add(2 * time.Second))
		buf := make([]byte, 2048)
		n, err := g.sock.Read(buf)
		if err != nil {
			continue
		}
		reply := string(buf[:n])
		return parseValidate(reply)
	}
	return gateEntry{ok: false, at: time.Now()}
}

func parseValidate(reply string) gateEntry {
	e := gateEntry{at: time.Now()}
	if !strings.HasPrefix(reply, "OK ") {
		return e
	}
	for _, kv := range strings.Fields(reply) {
		switch {
		case kv == "active=true":
			e.ok = true
		case strings.HasPrefix(kv, "role="):
			if e.role == "" { // first match wins
				e.role = strings.TrimPrefix(kv, "role=")
			}
		}
	}
	return e
}
