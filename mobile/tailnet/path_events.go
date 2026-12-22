// SPDX-License-Identifier: GPL-3.0-only
package main

import (
	"context"
	"net/netip"
	"strings"
	"sync"
	"tailscale.com/ipn/ipnstate"
	"tailscale.com/tailcfg"
	"time"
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
	at    time.Time
	key   string
	Event string
	AgeMs int64
	Peer  string
}
type pathEvents struct {
	mu      sync.Mutex
	pending []pathEvent
}

// Only recognize fixed event types. Never copy formatted log lines, keys,
// addresses or errors into the Android diagnostic stream.
func (q *pathEvents) logf(format string, args ...any) {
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
	if len(q.pending) < 128 {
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
	ids := map[string]string{}
	for k, p := range st.Peer {
		if p != nil {
			ids[k.ShortString()] = string(p.ID)
		}
	}
	for i := range batch {
		e := &batch[i]
		e.AgeMs = time.Since(e.at).Milliseconds()
		e.Peer = ids[e.key]
		e.key = ""
	}
	return batch
}
