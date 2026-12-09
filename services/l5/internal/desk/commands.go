package desk

import (
	"fmt"
	"regexp"
	"strconv"
	"strings"
	"time"
)

// Handle parses and answers one command datagram.
func (d *Desk) Handle(line string) string {
	f := strings.Fields(strings.TrimSpace(line))
	if len(f) == 0 {
		return "ERR empty command"
	}
	switch strings.ToUpper(f[0]) {
	case "HELP":
		if len(f) >= 2 {
			return d.helpCmd(strings.ToUpper(f[1]))
		}
		return d.helpOverview()
	case "AUTH":
		return d.cmdAuth(f)
	case "TICKET":
		return d.cmdTicket(f)
	case "VIEW":
		return d.cmdView(f)
	case "VALIDATE":
		return d.cmdValidate(f)
	case "RENEW":
		return d.cmdRenew(f)
	case "STATUS":
		return d.cmdStatus()
	case "KEYS":
		return d.cmdKeys()
	default:
		return "ERR unknown command (HELP lists commands)"
	}
}

func (d *Desk) helpOverview() string {
	return "OK commands: HELP AUTH TICKET VIEW VALIDATE RENEW STATUS KEYS\n" +
		"HELP <cmd> for details"
}

func (d *Desk) helpCmd(cmd string) string {
	switch cmd {
	case "AUTH":
		return "OK AUTH <name> — open a session (callsign; 'ops' is reserved)"
	case "TICKET":
		return "OK TICKET <sid> [minutes] — issue a ticket for a session (default 10, 1-60)"
	case "VIEW":
		return "OK VIEW <ticket> — verify and render a ticket (staff tickets show more)"
	case "VALIDATE":
		return "OK VALIDATE <ticket> — introspection: active, sub, role, exp"
	case "RENEW":
		return "OK RENEW <ticket> [minutes] — re-issue a ticket from the session record"
	case "STATUS":
		return "OK STATUS — list live sessions"
	case "KEYS":
		return "OK KEYS — list the key registry"
	default:
		return "ERR no help for " + cmd
	}
}

var nameRe = regexp.MustCompile(`^[A-Za-z0-9_-]{1,32}$`)

func (d *Desk) cmdAuth(f []string) string {
	if len(f) != 2 || !nameRe.MatchString(f[1]) {
		return "ERR usage: AUTH <name>"
	}
	name := f[1]
	if strings.EqualFold(name, "ops") {
		return "ERR service account"
	}
	sid := d.createSession(name)
	if sid == 0 {
		return "ERR too many sessions, try again later"
	}
	return fmt.Sprintf("OK sid %d", sid)
}

func (d *Desk) cmdTicket(f []string) string {
	if len(f) < 2 || len(f) > 3 {
		return "ERR usage: TICKET <sid> [minutes]"
	}
	sid, err := strconv.ParseUint(f[1], 10, 32)
	if err != nil {
		return "ERR bad sid"
	}
	minutes := 10
	if len(f) == 3 {
		minutes, err = strconv.Atoi(f[2])
		if err != nil || minutes < 1 || minutes > 60 {
			return "ERR minutes must be 1-60"
		}
	}
	s := d.getSession(uint32(sid))
	if s == nil {
		return "ERR unknown session"
	}
	if s.Name == "ops" || s.Role == RoleStaff {
		// internal accounts are display-only: no tickets for them, ever
		return "ERR service account"
	}
	ticket, err := d.Issue(s, time.Duration(minutes)*time.Minute)
	if err != nil {
		return "ERR " + err.Error()
	}
	return "OK " + ticket
}

func (d *Desk) cmdView(f []string) string {
	if len(f) != 2 {
		return "ERR usage: VIEW <ticket>"
	}
	c, err := d.Verify(f[1])
	if err != nil {
		return "ERR " + err.Error()
	}
	out := fmt.Sprintf("OK\nuser: %s\nrole: %s\nexp: %d", c.Sub, c.Role, c.Exp)
	if c.Role == RoleStaff {
		out += fmt.Sprintf("\nflag: %s\nnote: core service %s — present your ticket as x-ticket metadata",
			d.cfg.Flag, d.cfg.CoreHint)
	}
	return out
}

func (d *Desk) cmdValidate(f []string) string {
	if len(f) != 2 {
		return "ERR usage: VALIDATE <ticket>"
	}
	c, err := d.Verify(f[1])
	if err != nil {
		return "ERR invalid ticket: " + err.Error()
	}
	return fmt.Sprintf("OK active=true sub=%s role=%s exp=%d", c.Sub, c.Role, c.Exp)
}

func (d *Desk) cmdRenew(f []string) string {
	if len(f) < 2 || len(f) > 3 {
		return "ERR usage: RENEW <ticket> [minutes]"
	}
	c, err := d.Verify(f[1])
	if err != nil {
		return "ERR " + err.Error()
	}
	minutes := 10
	if len(f) == 3 {
		minutes, err = strconv.Atoi(f[2])
		if err != nil || minutes < 1 || minutes > 60 {
			return "ERR minutes must be 1-60"
		}
	}
	s := d.sessionByName(c.Sub)
	if s == nil {
		return "ERR unknown session"
	}
	if s.Name == "ops" || s.Role == RoleStaff {
		return "ERR service account"
	}
	ticket, err := d.Issue(s, time.Duration(minutes)*time.Minute)
	if err != nil {
		return "ERR " + err.Error()
	}
	return "OK " + ticket
}

func (d *Desk) cmdStatus() string {
	sessions := d.listSessions()
	if len(sessions) == 0 {
		return "OK no sessions"
	}
	parts := make([]string, 0, len(sessions))
	for _, s := range sessions {
		parts = append(parts, s.Name) // names only: session ids are private
	}
	return "OK " + strings.Join(parts, " ")
}

func (d *Desk) cmdKeys() string {
	return fmt.Sprintf("OK %s retired %s current", d.cfg.KidRetired, d.cfg.KidCurrent)
}
