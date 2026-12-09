// Package desk implements the l5 session desk: a small, real-looking IdP
// over UDP. One datagram = one command, one reply datagram. It issues
// JWT-like tickets (HMAC-SHA256) and answers introspection queries for the
// l6 gate. The key lookup for ticket verification lives in ticket.go.
package desk

import (
	"crypto/rand"
	"database/sql"
	"encoding/binary"
	"net"
	"os"
	"strings"
	"sync"
	"time"

	_ "modernc.org/sqlite"
)

type Config struct {
	Flag       string // FLAG_L5, revealed by VIEW of a staff ticket
	CoreHint   string // shown to staff on VIEW ("l7:50051")
	KidCurrent string
	KidRetired string
	KeyCurrent []byte
	KeyRetired []byte
}

func (c *Config) fillDefaults() {
	if c.Flag == "" {
		c.Flag = "ctfcup{layer5}"
	}
	if c.CoreHint == "" {
		c.CoreHint = "l7:50051"
	}
	if c.KidCurrent == "" {
		c.KidCurrent = "desk-26a"
	}
	if c.KidRetired == "" {
		c.KidRetired = "desk-25f"
	}
	// signing keys are random per boot unless the env sets them: guessable
	// default key material must never be a path to a forged ticket
	if len(c.KeyCurrent) == 0 {
		c.KeyCurrent = randomKey()
	}
	if len(c.KeyRetired) == 0 {
		c.KeyRetired = randomKey()
	}
}

func randomKey() []byte {
	b := make([]byte, 32)
	rand.Read(b)
	return b
}

// Session is a live session. Sessions are server-side and in-memory; the
// desk keeps no per-connection state.
type Session struct {
	Sid     uint32
	Name    string
	Role    string
	Expires time.Time
}

const (
	RoleVisitor = "visitor"
	RoleStaff   = "staff"

	sessionTTL = 2 * time.Hour
)

type Desk struct {
	cfg      Config
	db       *sql.DB
	mu       sync.Mutex
	sessions map[uint32]*Session
	nextSid  uint32
}

// New opens the key registry and starts the ops heartbeat.
func New(cfg Config) (*Desk, error) {
	cfg.fillDefaults()

	seed, err := os.CreateTemp("", "l5-keys-*.db")
	if err != nil {
		return nil, err
	}
	seedPath := seed.Name()
	seed.Close()

	db, err := sql.Open("sqlite", seedPath)
	if err != nil {
		return nil, err
	}
	if _, err := db.Exec(`CREATE TABLE keys (kid TEXT PRIMARY KEY, material BLOB, status TEXT)`); err != nil {
		return nil, err
	}
	_, err = db.Exec(`INSERT INTO keys (kid, material, status) VALUES (?, ?, ?), (?, ?, ?)`,
		cfg.KidRetired, cfg.KeyRetired, "retired",
		cfg.KidCurrent, cfg.KeyCurrent, "current")
	db.Close()
	if err != nil {
		return nil, err
	}
	ro, err := sql.Open("sqlite", "file:"+seedPath+"?mode=ro")
	if err != nil {
		return nil, err
	}
	if _, err := ro.Exec(`SELECT 1`); err != nil {
		return nil, err
	}
	d := &Desk{cfg: cfg, db: ro, sessions: map[uint32]*Session{}}
	d.keepOpsSignedIn()
	go d.opsHeartbeat()
	go d.sweeper()
	return d, nil
}

// opsHeartbeat keeps the desk's own ops service account signed in, so STATUS
// shows a live staff session.
func (d *Desk) opsHeartbeat() {
	for {
		time.Sleep(60 * time.Second)
		d.keepOpsSignedIn()
	}
}

func (d *Desk) keepOpsSignedIn() {
	d.mu.Lock()
	defer d.mu.Unlock()
	var s *Session
	for _, ss := range d.sessions {
		if ss.Name == "ops" {
			s = ss
			break
		}
	}
	if s == nil {
		s = &Session{Sid: d.newSidLocked(), Name: "ops", Role: RoleStaff, Expires: time.Now().Add(5 * time.Minute)}
		d.sessions[s.Sid] = s
	} else {
		s.Expires = time.Now().Add(5 * time.Minute)
	}
}

func (d *Desk) sweeper() {
	for {
		time.Sleep(30 * time.Second)
		now := time.Now()
		d.mu.Lock()
		for sid, s := range d.sessions {
			if s.Expires.Before(now) && s.Name != "ops" {
				delete(d.sessions, sid)
			}
		}
		d.mu.Unlock()
	}
}

func (d *Desk) newSidLocked() uint32 {
	// session ids are unguessable capabilities: STATUS never shows them, and
	// guessing another session's id must not be a path to anything
	for {
		var b [4]byte
		rand.Read(b[:])
		sid := binary.BigEndian.Uint32(b[:])
		if sid != 0 { // 0 is reserved for HELLO routing
			if _, taken := d.sessions[sid]; !taken {
				return sid
			}
		}
	}
}

const maxSessions = 10000

func (d *Desk) createSession(name string) uint32 {
	d.mu.Lock()
	defer d.mu.Unlock()
	if len(d.sessions) >= maxSessions {
		return 0
	}
	sid := d.newSidLocked()
	d.sessions[sid] = &Session{Sid: sid, Name: name, Role: RoleVisitor, Expires: time.Now().Add(sessionTTL)}
	return sid
}

func (d *Desk) getSession(sid uint32) *Session {
	d.mu.Lock()
	defer d.mu.Unlock()
	s := d.sessions[sid]
	if s == nil || s.Expires.Before(time.Now()) {
		return nil
	}
	s.Expires = time.Now().Add(sessionTTL)
	return s
}

func (d *Desk) sessionByName(name string) *Session {
	d.mu.Lock()
	defer d.mu.Unlock()
	for _, s := range d.sessions {
		if s.Name == name && s.Expires.After(time.Now()) {
			return s
		}
	}
	return nil
}

func (d *Desk) listSessions() []*Session {
	d.mu.Lock()
	defer d.mu.Unlock()
	var out []*Session
	for _, s := range d.sessions {
		if s.Expires.After(time.Now()) {
			out = append(out, s)
		}
	}
	// stable order by sid
	for i := 1; i < len(out); i++ {
		for j := i; j > 0 && out[j-1].Sid > out[j].Sid; j-- {
			out[j-1], out[j] = out[j], out[j-1]
		}
	}
	if len(out) > 12 {
		out = out[:12]
	}
	return out
}

// Serve listens on addr and answers one datagram per command.
func (d *Desk) Serve(addr string) error {
	pc, err := net.ListenPacket("udp", addr)
	if err != nil {
		return err
	}
	return d.ServePacket(pc)
}

// ServePacket answers commands arriving on an already-open packet conn.
func (d *Desk) ServePacket(pc net.PacketConn) error {
	buf := make([]byte, 2048)
	for {
		n, from, err := pc.ReadFrom(buf)
		if err != nil {
			return err
		}
		req := strings.TrimSpace(string(buf[:n]))
		reply := d.Handle(req)
		if len(reply) > 1200 { // replies must stay datagram-sized
			reply = reply[:1200]
		}
		pc.WriteTo([]byte(reply), from)
	}
}
