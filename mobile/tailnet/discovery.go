// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"context"
	"encoding/json"
	"net"
	"net/netip"
	"sync"
	"time"

	"tailscale.com/ipn"
	"tailscale.com/ipn/ipnstate"
	"tailscale.com/tailcfg"
)

const discoveryGrace = 1500 * time.Millisecond

type mobileDiscovery struct {
	ctx     context.Context
	cancel  context.CancelFunc
	account nodeAccount

	mu          sync.Mutex
	initialized bool
	peers       map[tailcfg.StableNodeID]*discoveryPeer
	early       map[tailcfg.StableNodeID]time.Time
}

type discoveryPeer struct {
	ip       netip.Addr
	online   bool
	deadline time.Time
	request  time.Time
	changed  chan struct{}
}

func (m *MobileTailnetManager) resetDiscoveryLocked() {
	if m.discovery != nil {
		m.discovery.cancel()
		m.discovery = nil
	}
}

func (m *MobileTailnetManager) observeDiscoveryLocked(st *ipnstate.Status, peers []mobilePeer) {
	n := m.activeNode
	s := n.snapshot.Load()
	if s == nil {
		if st.BackendState == ipn.NeedsLogin.String() {
			m.resetDiscoveryLocked()
		}
		return
	}
	if m.discovery == nil || m.discovery.account != s.account {
		m.resetDiscoveryLocked()
		ctx, cancel := context.WithCancel(m.ctx)
		d := &mobileDiscovery{ctx: ctx, cancel: cancel, account: s.account}
		m.discovery = d
		for _, ip := range st.TailscaleIPs {
			if n.server != nil && ip.IsValid() {
				go d.listen(n, ip)
			}
		}
	}
	m.discovery.observe(peers, time.Now())
}

// The initial list includes offline devices. Subsequent offline -> online
// transitions start one shared deadline, independent of RPC retries.
func (d *mobileDiscovery) observe(peers []mobilePeer, now time.Time) {
	d.mu.Lock()
	defer d.mu.Unlock()
	next := make(map[tailcfg.StableNodeID]*discoveryPeer, len(peers))
	for _, p := range peers {
		id := tailcfg.StableNodeID(p.ID)
		old := d.peers[id]
		if old != nil && old.ip == p.IP && old.online == p.Online {
			next[id] = old
			continue
		}
		entry := &discoveryPeer{ip: p.IP, online: p.Online, changed: make(chan struct{})}
		entry.request = d.early[id]
		if old != nil && old.ip == p.IP && !old.online {
			entry.request = old.request
		}
		if d.initialized && p.Online {
			// A verified packet may precede the online bit in the next poll.
			if !entry.request.After(now.Add(-discoveryGrace)) {
				entry.deadline = now.Add(discoveryGrace)
			}
		}
		next[id] = entry
	}
	for id, old := range d.peers {
		if next[id] != old {
			close(old.changed)
		}
	}
	d.peers = next
	for id, at := range d.early {
		if next[id] != nil || !at.After(now.Add(-discoveryGrace)) {
			delete(d.early, id)
		}
	}
	d.initialized = d.initialized || len(peers) != 0
}

// LastHandshake cannot identify a presence request. Only consume requests
// on the existing tsnet stack. Never publish a host or write a reply.
func (d *mobileDiscovery) listen(n *embeddedNode, ip netip.Addr) {
	addr := netip.AddrPortFrom(ip, presencePort).String()
	for d.ctx.Err() == nil {
		conn, err := n.server.ListenPacket("udp", addr)
		if err == nil {
			stop := context.AfterFunc(d.ctx, func() { _ = conn.Close() })
			d.receive(n, conn)
			if stop() {
				_ = conn.Close()
			}
		}
		select {
		case <-d.ctx.Done():
			return
		case <-time.After(time.Second):
		}
	}
}

func (d *mobileDiscovery) receive(n *embeddedNode, conn net.PacketConn) {
	buf := make([]byte, presenceSize+1)
	for d.ctx.Err() == nil {
		count, source, err := conn.ReadFrom(buf)
		if err != nil {
			return
		}
		addr, ok := source.(*net.UDPAddr)
		if !ok || !validPresence(buf[:count], 1) {
			continue
		}
		now := time.Now()
		id := n.inboundPeer(d.account, addr.AddrPort().Addr().Unmap())
		if id == "" {
			continue
		}
		d.mu.Lock()
		if p := d.peers[id]; p != nil {
			p.request = now
			if !p.deadline.IsZero() {
				p.deadline = time.Time{}
				close(p.changed)
				p.changed = make(chan struct{})
			}
		} else {
			// The node's background status refresh can precede the UI poll.
			if d.early == nil {
				d.early = make(map[tailcfg.StableNodeID]time.Time)
			}
			d.early[id] = now
		}
		d.mu.Unlock()
	}
}

// Wait outside the manager lock and before both primePath and the UDP budget.
// probePresence still validates the complete request and current owner.
func (d *mobileDiscovery) wait(ctx context.Context, raw json.RawMessage) bool {
	var args struct {
		PeerID tailcfg.StableNodeID `json:"peerId"`
	}
	if json.Unmarshal(raw, &args) != nil {
		return true
	}
	d.mu.Lock()
	p := d.peers[args.PeerID]
	if p == nil {
		d.mu.Unlock()
		return d.ctx.Err() == nil && ctx.Err() == nil
	}
	delay, changed := time.Until(p.deadline), p.changed
	d.mu.Unlock()
	if delay > 0 {
		timer := time.NewTimer(delay)
		defer timer.Stop()
		select {
		case <-ctx.Done():
			return false
		case <-d.ctx.Done():
			return false
		case <-changed:
		case <-timer.C:
		}
	}
	d.mu.Lock()
	defer d.mu.Unlock()
	return d.peers[args.PeerID] == p && d.ctx.Err() == nil && ctx.Err() == nil
}
