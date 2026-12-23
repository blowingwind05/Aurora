// SPDX-License-Identifier: GPL-3.0-only
package main

import (
	"context"
	"net/netip"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"tailscale.com/ipn"
	"tailscale.com/ipn/ipnstate"
	"tailscale.com/tailcfg"
)

type discoveryPinger interface {
	Ping(context.Context, netip.Addr, tailcfg.PingType) (*ipnstate.PingResult, error)
}

// Disco runs outside the data tunnel. Give the first datagram a responsive
// route when possible, without making a pong a prerequisite for streaming.
func primePath(parent context.Context, client discoveryPinger, ip netip.Addr) string {
	ctx, cancel := context.WithTimeout(parent, 450*time.Millisecond)
	defer cancel()
	p, err := client.Ping(ctx, ip, tailcfg.PingDisco)
	switch {
	case ctx.Err() != nil:
		return "timeout"
	case err != nil || p == nil || p.Err != "":
		return "failed"
	case p.PeerRelay != "":
		return "peer_relay"
	case p.DERPRegionID != 0:
		return "derp"
	case p.Endpoint != "":
		return "direct"
	default:
		return "unknown"
	}
}

type pathEvent struct {
	at         time.Time
	key        string
	Event      string
	AgeMs      int64
	Peer       string
	ElapsedMs  *int64 `json:",omitempty"`
	DurationMs *int64 `json:",omitempty"`
}
type pathEvents struct {
	mu      sync.Mutex
	pending []pathEvent
	started time.Time
	seen    map[string]bool
	ready   atomic.Bool
}

func newPathEvents(started time.Time) *pathEvents {
	if started.IsZero() {
		started = time.Now()
	}
	zero := int64(0)
	q := &pathEvents{
		started: started, seen: make(map[string]bool),
		pending: []pathEvent{{at: started, Event: "startup_begin", ElapsedMs: &zero}},
	}
	q.startup("startup_node", started)
	return q
}

// Only fixed stage labels are passed here. Keep the original event timestamp
// even if Android does not poll account-status until after startup.
func (q *pathEvents) startup(stage string, since time.Time) {
	if q.ready.Load() || q.started.IsZero() {
		return
	}
	q.mu.Lock()
	defer q.mu.Unlock()
	if q.seen[stage] || q.ready.Load() {
		return
	}
	q.seen[stage] = true
	now := time.Now()
	elapsed := now.Sub(q.started).Milliseconds()
	e := pathEvent{at: now, Event: stage, ElapsedMs: &elapsed}
	if !since.IsZero() {
		ms := now.Sub(since).Milliseconds()
		e.DurationMs = &ms
	}
	q.pending = append(q.pending, e)
	if stage == "startup_snapshot" {
		q.ready.Store(true)
	}
}

// Tailscale's control client logs these milestones before LocalClient.Status
// sees them. Match only the format string. Never render the arguments.
func (q *pathEvents) controlStartup(format string, args []any) {
	switch {
	case strings.Contains(format, "control: doLogin("):
		q.startup("startup_control", time.Time{})
	case strings.Contains(format, "control: RegisterReq: onode="):
		q.startup("startup_register", time.Time{})
	case strings.Contains(format, "control: RegisterReq: got response;"):
		q.startup("startup_reply", time.Time{})
	case strings.Contains(format, "mapRoutine: netmap received:") && len(args) > 0 && args[0] == true:
		q.startup("startup_netmap", time.Time{})
	case strings.Contains(format, "Switching ipn state %v -> %v") && len(args) > 1 && args[1] == ipn.Running:
		q.startup("startup_running", time.Time{})
	}
}

// Only recognize fixed event types. Never copy formatted log lines, keys,
// addresses or errors into the Android diagnostic stream.
func (q *pathEvents) logf(format string, args ...any) {
	if !q.ready.Load() && !q.started.IsZero() {
		q.controlStartup(format, args)
	}
	var event string
	switch {
	case strings.Contains(format, "Sending handshake initiation"):
		event = "wg_start"
	case strings.Contains(format, "Received handshake response"):
		event = "wg_response"
	case strings.Contains(format, "Received handshake initiation"):
		event = "wg_inbound"
	case strings.Contains(format, "Sending handshake response"):
		event = "wg_respond"
	case strings.Contains(format, "Failed to send handshake"):
		event = "wg_send_failed"
	case strings.Contains(format, "Handshake did not complete"):
		event = "wg_incomplete"
	case strings.Contains(format, "magicsock: disco: node") && strings.Contains(format, "now using"):
		event = "path_selected"
	case strings.Contains(format, "adding connection to derp-"):
		event = "derp_start"
	case strings.Contains(format, "connected; connGen="):
		event = "derp_connected"
	case strings.Contains(format, "derp.Send("):
		event = "derp_send_error"
	default:
		return
	}
	e := pathEvent{at: time.Now(), Event: event}
	if len(args) > 0 && !strings.HasPrefix(event, "derp_") {
		e.key, _ = args[0].(string)
	}
	q.mu.Lock()
	defer q.mu.Unlock()
	limit := 128
	if !q.started.IsZero() && !q.ready.Load() {
		limit -= 10 // Reserve the one-time startup milestones even during a burst.
	}
	if len(q.pending) < limit {
		q.pending = append(q.pending, e)
	}
}
func (q *pathEvents) drain(st *ipnstate.Status) []pathEvent {
	q.mu.Lock()
	batch := q.pending
	q.pending = nil
	q.mu.Unlock()
	if len(batch) == 0 {
		return nil
	}
	var ids map[string]string
	now := time.Now()
	for i := range batch {
		e := &batch[i]
		e.AgeMs = now.Sub(e.at).Milliseconds()
		if e.key == "" {
			continue
		}
		if ids == nil {
			ids = make(map[string]string, len(st.Peer))
			for k, p := range st.Peer {
				if p != nil {
					ids[k.ShortString()] = string(p.ID)
				}
			}
		}
		e.Peer = ids[e.key]
		e.key = ""
	}
	return batch
}
