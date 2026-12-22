// SPDX-License-Identifier: GPL-3.0-only
package main

import (
	"context"
	"encoding/json"
	"net/netip"
	"strings"
	"tailscale.com/ipn/ipnstate"
	"tailscale.com/tailcfg"
	"testing"
	"time"
)

type testDisco struct{ reply *ipnstate.PingResult }

func (p testDisco) Ping(ctx context.Context, ip netip.Addr, typ tailcfg.PingType) (*ipnstate.PingResult, error) {
	if p.reply == nil {
		<-ctx.Done()
		return nil, ctx.Err()
	}
	return p.reply, nil
}
func TestMobileDisco(t *testing.T) {
	for want, r := range map[string]*ipnstate.PingResult{"timeout": nil, "failed": {Err: "error"}, "derp": {DERPRegionID: 1}, "direct": {Endpoint: "local"}, "peer_relay": {PeerRelay: "relay", Endpoint: "local"}} {
		start := time.Now()
		if got := primePath(t.Context(), testDisco{r}, netip.MustParseAddr("100.64.0.1")); got != want || time.Since(start) > time.Second {
			t.Fatal(want, got)
		}
	}
}
func TestPathEventsMinimal(t *testing.T) {
	q := &pathEvents{}
	q.logf("unrelated private data")
	q.logf("wg: [v2] %v - Sending handshake initiation", "private")
	q.logf("wg: [v2] %s - Handshake did not complete after %d seconds", "private", 5)
	q.logf("wg: [v2] %v - Received handshake response", "private")
	batch := q.drain(&ipnstate.Status{})
	data, _ := json.Marshal(batch)
	if len(batch) != 3 || batch[1].Event != "wg_incomplete" || strings.Contains(string(data), "private") || len(q.drain(&ipnstate.Status{})) != 0 {
		t.Fatal(string(data))
	}
}
