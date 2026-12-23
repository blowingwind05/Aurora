// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"context"
	"net/netip"
	"testing"
	"time"

	"tailscale.com/ipn/ipnstate"
	"tailscale.com/tailcfg"
	"tailscale.com/tstime/mono"
	"tailscale.com/types/key"
)

type pathFixture struct {
	s     *ipnstate.Status
	reply *ipnstate.PingResult
	pings int
	after func()
}

func (f *pathFixture) Status(context.Context) (*ipnstate.Status, error) { return f.s, nil }
func (f *pathFixture) Ping(context.Context, netip.Addr, tailcfg.PingType) (*ipnstate.PingResult, error) {
	f.pings++
	if f.after != nil {
		f.after()
	}
	return f.reply, nil
}

func TestPathObservation(t *testing.T) {
	addr := netip.MustParseAddr("100.65.1.2")
	p := &ipnstate.PeerStatus{ID: "peer", UserID: 123, Active: true, Relay: "sea", TailscaleIPs: []netip.Addr{addr}}
	f := &pathFixture{s: &ipnstate.Status{BackendState: "Running",
		CurrentTailnet: &ipnstate.TailnetStatus{StableID: "net"},
		Self:           &ipnstate.PeerStatus{ID: "self", UserID: 123}, TailscaleIPs: []netip.Addr{netip.MustParseAddr("100.65.1.1")},
		Peer: map[key.NodePublic]*ipnstate.PeerStatus{{}: p}}}
	check := func(want string) {
		t.Helper()
		if got := observePath(t.Context(), f, []byte(`{"peerId":"peer","address":"100.65.1.2","self":"self"}`)); got != want {
			t.Fatalf("got %q want %q", got, want)
		}
	}
	// Model an embedded clock ten minutes behind wall time after suspend.
	now := mono.Now().Add(-10 * time.Minute)
	target := pathTarget{Self: "self", PeerID: p.ID, Address: addr}
	p.LastWrite = now.Add(-time.Second).WallTime()
	if target.activePeer(f.s, now) != p {
		t.Fatal("fresh send rejected after suspend")
	}
	p.LastWrite = now.Add(-8 * time.Second).WallTime()
	if target.activePeer(f.s, now) != nil {
		t.Fatal("expired send accepted after suspend")
	}
	p.LastWrite = mono.Now().WallTime()
	check("unknown") // Configured region only.
	f.reply = &ipnstate.PingResult{IP: addr.String(), DERPRegionID: 1}
	check("derp")
	testStreamPath(t, &pathFixture{s: f.s, reply: f.reply}, p, addr)
	p.CurAddr = "192.0.2.1:41641"
	check("direct")
	p.PeerRelay = "192.0.2.2:7777:vni:12"
	check("unknown")
	p.CurAddr = ""
	check("peer-relay")
	p.Active = false
	check("unknown")
	if f.pings != 2 {
		t.Fatal("unnecessary probe")
	}
	p.Active = true
	p.LastWrite = mono.Now().WallTime().Add(-time.Minute)
	check("unknown")
	p.LastWrite = mono.Now().WallTime()
	p.PeerRelay = "malformed"
	check("unknown")
	p.PeerRelay = ""
	f.reply.NodeIP = "100.65.1.3"
	check("unknown")
	f.reply.NodeIP = addr.String()
	f.after = func() { p.ID = "replaced" }
	check("unknown")
	p.ID = "peer"
	f.after = func() { p.CurAddr = "192.0.2.3:41641" }
	check("direct")
	f.s.Self.ID = "other"
	check("unknown")
}

func testStreamPath(t *testing.T, f *pathFixture, p *ipnstate.PeerStatus, addr netip.Addr) {
	t.Helper()
	n := &embeddedNode{leases: map[string]nodeLease{"active": {peer: addr, id: p.ID}}}
	n.snapshot.Store(snapshotFromStatus(f.s))
	open := []byte(`{"lease":"active"}`)
	if got := n.streamPath(t.Context(), f, open); got != "derp" {
		t.Fatal(got)
	}
	before := f.pings
	if got := n.streamPath(t.Context(), f, []byte(`{"lease":"old"}`)); got != "unknown" || f.pings != before {
		t.Fatal("inactive stream initiated a probe", got)
	}
	f.after = func() {
		n.mu.Lock()
		delete(n.leases, "active")
		n.mu.Unlock()
	}
	if got := n.streamPath(t.Context(), f, open); got != "unknown" {
		t.Fatal("late reply survived lease closure", got)
	}
}
