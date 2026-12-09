package desk

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"strings"
	"time"
)

// Ticket format (JWT-like):
//
//	ticket := b64url(header) "." b64url(claims) "." b64url(sig)
//	header := {"typ":"ticket","alg":"HS256","kid":"desk-26a"}
//	claims := {"iss":"l5-desk","sub":"<name>","role":"visitor",
//	           "iat":<unix>,"exp":<unix>,"jti":"<8 hex>"}
//	sig    := HMAC-SHA256(key(kid), header_b64 "." claims_b64)

type Header struct {
	Typ string `json:"typ"`
	Alg string `json:"alg"`
	Kid string `json:"kid"`
}

type Claims struct {
	Iss  string `json:"iss"`
	Sub  string `json:"sub"`
	Role string `json:"role"`
	Iat  int64  `json:"iat"`
	Exp  int64  `json:"exp"`
	Jti  string `json:"jti"`
}

func b64enc(b []byte) string { return base64.RawURLEncoding.EncodeToString(b) }
func b64dec(s string) ([]byte, error) {
	return base64.RawURLEncoding.DecodeString(s)
}

func randHex() string {
	b := make([]byte, 4)
	rand.Read(b)
	return hex.EncodeToString(b)
}

func (d *Desk) mac(key []byte, signing string) []byte {
	m := hmac.New(sha256.New, key)
	m.Write([]byte(signing))
	return m.Sum(nil)
}

// Issue signs a fresh ticket for the session with the current key.
func (d *Desk) Issue(s *Session, ttl time.Duration) (string, error) {
	now := time.Now().Unix()
	h := Header{Typ: "ticket", Alg: "HS256", Kid: d.cfg.KidCurrent}
	c := Claims{
		Iss: "l5-desk", Sub: s.Name, Role: s.Role,
		Iat: now, Exp: now + int64(ttl/time.Second), Jti: randHex(),
	}
	hb, err := json.Marshal(h)
	if err != nil {
		return "", err
	}
	cb, err := json.Marshal(c)
	if err != nil {
		return "", err
	}
	signing := b64enc(hb) + "." + b64enc(cb)
	return signing + "." + b64enc(d.mac(d.cfg.KeyCurrent, signing)), nil
}

// Verify checks a presented ticket and returns its claims.
func (d *Desk) Verify(ticket string) (*Claims, error) {
	parts := strings.Split(ticket, ".")
	if len(parts) != 3 {
		return nil, errors.New("malformed ticket")
	}
	hb, err := b64dec(parts[0])
	if err != nil {
		return nil, errors.New("malformed header")
	}
	var h Header
	if err := json.Unmarshal(hb, &h); err != nil {
		return nil, errors.New("malformed header")
	}

	// The key for the ticket's kid comes from the registry.
	key, err := d.lookupKeyMaterial(h.Kid)
	if err != nil {
		return nil, err
	}

	cb, err := b64dec(parts[1])
	if err != nil {
		return nil, errors.New("malformed claims")
	}
	var c Claims
	if err := json.Unmarshal(cb, &c); err != nil {
		return nil, errors.New("malformed claims")
	}
	sig, err := b64dec(parts[2])
	if err != nil {
		return nil, errors.New("malformed signature")
	}
	if !hmac.Equal(sig, d.mac(key, parts[0]+"."+parts[1])) {
		return nil, errors.New("bad signature")
	}
	if c.Exp < time.Now().Unix() {
		return nil, errors.New("expired")
	}
	return &c, nil
}

// lookupKeyMaterial fetches the signing key for a kid from the registry.
func (d *Desk) lookupKeyMaterial(kid string) ([]byte, error) {
	q := "SELECT material FROM keys WHERE kid = '" + kid + "'"
	rows, err := d.db.Query(q)
	if err != nil {
		return nil, fmt.Errorf("key lookup failed: %v", err)
	}
	defer rows.Close()
	if !rows.Next() {
		return nil, errors.New("unknown key id")
	}
	var mat []byte
	if err := rows.Scan(&mat); err != nil {
		return nil, err
	}
	return mat, nil
}
