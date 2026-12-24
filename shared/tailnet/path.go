// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"context"
	"encoding/json"
	"net/netip"
	"slices"
	"strconv"
	"strings"
	"time"

	"tailscale.com/ipn/ipnstate"
	"tailscale.com/tailcfg"
	"tailscale.com/tstime/mono"
)

type pathClient interface {
	Status(context.Context) (*ipnstate.Status, error)
	Ping(context.Context, netip.Addr, tailcfg.PingType) (*ipnstate.PingResult, error)
}

type pathTarget struct {
	Self    tailcfg.StableNodeID
	PeerID  tailcfg.StableNodeID
	Address netip.Addr
}

// A diagnostics read must never refresh the authorization snapshot or retire leases.
func (t pathTarget) activePeer(s *ipnstate.Status, now mono.Time) *ipnstate.PeerStatus {
	if s == nil || t.Self == "" || t.PeerID == "" || !t.Address.IsValid() {
		return nil
	}
	snapshot := snapshotFromStatus(s)
	if snapshot == nil || snapshot.account.id != t.Self || snapshot.peers[t.Address] != t.PeerID {
		return nil
	}
	var found *ipnstate.PeerStatus
	for _, p := range s.Peer {
		if p == nil || p.ID != t.PeerID {
			continue
		}
		// Active can remain true for two minutes after traffic stops.
		// Embedded magicsock exports lastSendExt.WallTime(). Its process-local
		// clock can lag system time after Android suspend or a clock change.
		age := now.WallTime().Sub(p.LastWrite)
		if found != nil || !p.Active || age < -time.Second || age >= 8*time.Second || !slices.Contains(p.TailscaleIPs, t.Address) {
			return nil
		}
		found = p
	}
	return found
}

func pathEvidence(endpoint, peerRelay string, derp bool) string {
	switch {
	case endpoint != "" && peerRelay == "" && !derp:
		if addr, err := netip.ParseAddrPort(endpoint); err == nil && addr.Port() != 0 {
			return "direct"
		}
	case peerRelay != "" && endpoint == "" && !derp:
		address, id, ok := strings.Cut(peerRelay, ":vni:")
		addr, addrErr := netip.ParseAddrPort(address)
		_, idErr := strconv.ParseUint(id, 10, 32)
		if ok && addrErr == nil && addr.Port() != 0 && idErr == nil {
			return "peer-relay"
		}
	case derp && endpoint == "" && peerRelay == "":
		return "derp"
	}
	return "unknown"
}

func observePath(parent context.Context, client pathClient, raw json.RawMessage) string {
	var target pathTarget
	if err := decodeParams(raw, &target); err != nil {
		return "unknown"
	}
	return target.observe(parent, client)
}

// A mobile controller owns the relay lease, not necessarily the discovery
// record that supplied the peer's stable ID. Resolve both ends from that lease.
func (n *embeddedNode) leaseTarget(lease string) (pathTarget, bool) {
	n.mu.Lock()
	defer n.mu.Unlock()
	entry, ok := n.leases[lease]
	snapshot := n.snapshot.Load()
	if !ok || snapshot == nil || entry.id == "" || snapshot.peers[entry.peer] != entry.id {
		return pathTarget{}, false
	}
	return pathTarget{Self: snapshot.account.id, PeerID: entry.id, Address: entry.peer}, true
}

func (n *embeddedNode) streamPath(ctx context.Context, client pathClient, raw json.RawMessage) string {
	var args struct{ Lease string }
	if err := decodeParams(raw, &args); err != nil || args.Lease == "" {
		return "unknown"
	}
	target, ok := n.leaseTarget(args.Lease)
	if !ok {
		return "unknown"
	}
	// Do not hold the node lock over status or a network probe.
	path := target.observe(ctx, client)
	if current, valid := n.leaseTarget(args.Lease); !valid || current != target {
		return "unknown"
	}
	return path
}

func (target pathTarget) observe(parent context.Context, client pathClient) string {
	ctx, cancel := context.WithTimeout(parent, 1500*time.Millisecond)
	defer cancel()
	status, err := client.Status(ctx)
	if err != nil {
		return "unknown"
	}
	p := target.activePeer(status, mono.Now())
	if p == nil {
		return "unknown"
	}
	if p.CurAddr != "" || p.PeerRelay != "" {
		return pathEvidence(p.CurAddr, p.PeerRelay, false)
	}

	// Relay is the peer's home region. Only an actual reply can confirm DERP.
	pong, err := client.Ping(ctx, target.Address, tailcfg.PingDisco)
	if err != nil || pong == nil || pong.Err != "" || pong.IP != target.Address.String() {
		return "unknown"
	}
	status, err = client.Status(ctx)
	if err != nil || ctx.Err() != nil {
		return "unknown"
	}
	p = target.activePeer(status, mono.Now())
	if p == nil {
		return "unknown"
	}
	if pong.NodeIP != "" {
		ip, err := netip.ParseAddr(pong.NodeIP)
		if err != nil || !slices.Contains(p.TailscaleIPs, ip) {
			return "unknown"
		}
	}
	// A direct path may have become active while the probe was in flight.
	if p.CurAddr != "" || p.PeerRelay != "" {
		return pathEvidence(p.CurAddr, p.PeerRelay, false)
	}
	return pathEvidence(pong.Endpoint, pong.PeerRelay, pong.DERPRegionID > 0)
}
