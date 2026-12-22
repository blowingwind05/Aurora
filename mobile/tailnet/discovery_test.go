// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"context"
	"encoding/json"
	"io"
	"net"
	"net/netip"
	"testing"
	"time"

	"tailscale.com/tailcfg"
)

func TestMobileOnlineTransitions(t *testing.T) {
	now := time.Now()
	d := &mobileDiscovery{ctx: t.Context()}
	a := mobilePeer{ID: "a", IP: netip.MustParseAddr("100.65.1.2"), Online: true}
	b := mobilePeer{ID: "b", IP: netip.MustParseAddr("100.65.1.3")}
	d.observe(nil, now)
	d.observe([]mobilePeer{a, b}, now)
	if !d.peers["a"].deadline.IsZero() {
		t.Fatal("empty list consumed first scan")
	}
	b.Online = true
	d.observe([]mobilePeer{a, b}, now)
	d.observe([]mobilePeer{a, b}, now.Add(time.Second))
	if !d.peers["b"].deadline.Equal(now.Add(1500*time.Millisecond)) || !d.peers["a"].deadline.IsZero() {
		t.Fatal("poll moved the deadline or held an established peer")
	}
	d.observe(nil, now)
	d.observe([]mobilePeer{a}, now.Add(-discoveryGrace+40*time.Millisecond))
	start := time.Now()
	if !d.wait(t.Context(), json.RawMessage(`{"peerId":"a"}`)) || time.Since(start) < 20*time.Millisecond {
		t.Fatal("reappearing peer skipped timeout")
	}
}

type discoveryPacket struct {
	net.PacketConn
	source netip.Addr
	kind   byte
}

func (c *discoveryPacket) ReadFrom(buf []byte) (int, net.Addr, error) {
	if c.kind == 0 {
		return 0, nil, io.EOF
	}
	copy(buf, presenceMagic)
	buf[presenceKind] = c.kind
	c.kind = 0
	return presenceSize, net.UDPAddrFromAddrPort(netip.AddrPortFrom(c.source, 12345)), nil
}

func TestMobilePassiveRequest(t *testing.T) {
	ip := netip.MustParseAddr("100.65.1.2")
	n := &embeddedNode{ctx: t.Context()}
	s := &nodeSnapshot{account: nodeAccount{owner: 1}, peers: map[netip.Addr]tailcfg.StableNodeID{ip: "pc"}}
	n.snapshot.Store(s)
	d := &mobileDiscovery{ctx: t.Context(), account: s.account, initialized: true}
	pc := mobilePeer{ID: "pc", IP: ip, Online: true}
	d.observe([]mobilePeer{pc}, time.Now())
	ready := d.peers["pc"].changed
	s.verified.Store(ip, false)
	d.receive(n, &discoveryPacket{source: ip, kind: 1})
	s.verified.Store(ip, true)
	d.receive(n, &discoveryPacket{source: ip, kind: 2})
	select {
	case <-ready:
		t.Fatal("unverified request or reply released probe")
	default:
	}
	d.receive(n, &discoveryPacket{source: ip, kind: 1})
	select {
	case <-ready:
	default:
		t.Fatal("request did not wake waiters")
	}
	d.observe(nil, time.Now())
	d.receive(n, &discoveryPacket{source: ip, kind: 1})
	d.observe([]mobilePeer{pc}, time.Now())
	if !d.peers["pc"].deadline.IsZero() {
		t.Fatal("missed request before status poll")
	}
	pc.Online = false
	d.observe([]mobilePeer{pc}, time.Now())
	pc.Online = true
	d.observe([]mobilePeer{pc}, time.Now())
	if d.peers["pc"].deadline.IsZero() {
		t.Fatal("reused request across offline transition")
	}
}

func TestMobileDiscoveryCancel(t *testing.T) {
	for _, method := range []string{"presence", "presence-warm", "presence-prime"} {
		ctx, cancel := context.WithCancel(t.Context())
		d := &mobileDiscovery{ctx: ctx, cancel: cancel, initialized: true}
		d.observe([]mobilePeer{{ID: "pc", Online: true}}, time.Now())
		m := &MobileTailnetManager{activeNode: &embeddedNode{ctx: t.Context()}, discovery: d}
		params := json.RawMessage(`{"peerId":"pc"}`)
		caller, stop := context.WithCancel(t.Context())
		stop()
		if _, err := m.handleRPC(caller, method, params); err != context.Canceled {
			t.Fatal(method, err)
		}
		done := make(chan error, 1)
		go func() {
			_, err := m.handleRPC(t.Context(), method, params)
			done <- err
		}()
		time.Sleep(10 * time.Millisecond)
		m.mu.Lock()
		m.resetDiscoveryLocked()
		m.mu.Unlock()
		select {
		case err := <-done:
			if err != nil {
				t.Fatal(method, err)
			}
		case <-time.After(time.Second):
			t.Fatal("switch did not cancel", method)
		}
	}
}
