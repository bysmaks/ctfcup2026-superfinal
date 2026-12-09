package desk

import (
	"crypto/rand"
	"database/sql"
	"encoding/binary"
	"errors"
	"net"
	"strings"
	"sync"
	"time"

	_ "modernc.org/sqlite"
)

type Config struct {
	Flag       string
	CoreHint   string
	KidCurrent string
	KidRetired string
	KeyCurrent []byte
	KeyRetired []byte
}

func (c *Config) fillDefaults() {
	if c.CoreHint == "" {
		c.CoreHint = "l7:50051"
	}
	if c.KidCurrent == "" {
		c.KidCurrent = "desk-26a"
	}
	if c.KidRetired == "" {
		c.KidRetired = "desk-25f"
	}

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

func New(cfg Config) (*Desk, error) {
	if cfg.Flag == "" {
		return nil, errors.New("flag is not set")
	}
	cfg.fillDefaults()
	db, err := sql.Open("sqlite", ":memory:")
	if err != nil {
		return nil, err
	}
	if _, err := db.Exec(`CREATE TABLE keys (kid TEXT PRIMARY KEY, material BLOB, status TEXT)`); err != nil {
		return nil, err
	}
	_, err = db.Exec(`INSERT INTO keys (kid, material, status) VALUES (?, ?, ?), (?, ?, ?)`,
		cfg.KidRetired, cfg.KeyRetired, "retired",
		cfg.KidCurrent, cfg.KeyCurrent, "current")
	if err != nil {
		return nil, err
	}
	d := &Desk{cfg: cfg, db: db, sessions: map[uint32]*Session{}}
	d.keepOpsSignedIn()
	go d.opsHeartbeat()
	go d.sweeper()
	return d, nil
}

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

	for {
		var b [4]byte
		rand.Read(b[:])
		sid := binary.BigEndian.Uint32(b[:])
		if sid != 0 {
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

func (d *Desk) Serve(addr string) error {
	pc, err := net.ListenPacket("udp", addr)
	if err != nil {
		return err
	}
	return d.ServePacket(pc)
}

func (d *Desk) ServePacket(pc net.PacketConn) error {
	buf := make([]byte, 2048)
	for {
		n, from, err := pc.ReadFrom(buf)
		if err != nil {
			return err
		}
		req := strings.TrimSpace(string(buf[:n]))
		reply := d.Handle(req)
		if len(reply) > 1200 {
			reply = reply[:1200]
		}
		pc.WriteTo([]byte(reply), from)
	}
}
