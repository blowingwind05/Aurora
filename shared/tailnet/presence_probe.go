// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"net/netip"
	"os"
	"time"

	"tailscale.com/tailcfg"
)

const (
	presencePort     = 48988
	presenceSize     = 192
	presenceKind     = 17
	presenceNonceEnd = 34
)

var errNoPresenceReply = errors.New("no presence reply before deadline")

const presenceMagic = "AURORA/PRESENCE/1"

// Probes run independently of route mutations. Both the selected address and the
// stable peer ID must still belong to the current owner when the reply is read.
func (n *embeddedNode) handlePresence(parent context.Context, raw json.RawMessage) (any, error) {
	return n.probePresence(parent, raw, 650*time.Millisecond, nil)
}

func (n *embeddedNode) probePresence(parent context.Context, raw json.RawMessage, budget time.Duration, prepare func(context.Context, netip.Addr)) (any, error) {
	var args struct {
		PeerID  tailcfg.StableNodeID `json:"peerId"`
		Address string               `json:"address"`
		Once    bool                 `json:"once"`
		Packet  []byte               `json:"packet"`
	}
	if err := decodeParams(raw, &args); err != nil {
		return nil, err
	}
	if !validPresence(args.Packet, 1) {
		return nil, errors.New("invalid presence request packet")
	}
	ip, err := netip.ParseAddr(args.Address)
	if err != nil || !ip.IsValid() {
		return nil, errors.New("presence requires a literal tailnet peer address")
	}
	ctx, cancel := context.WithTimeout(parent, budget)
	defer cancel()
	snapshot := n.snapshot.Load()
	if snapshot == nil || args.PeerID == "" || snapshot.peers[ip] != args.PeerID ||
		!n.verifyPeer(ctx, snapshot, ip, args.PeerID) {
		return nil, errors.New("presence peer is not an untagged device of the current account")
	}
	if prepare != nil {
		prepare(ctx, ip)
		if !n.verifyPeer(ctx, snapshot, ip, args.PeerID) {
			return nil, errors.New("presence peer identity changed")
		}
	}
	peer := netip.AddrPortFrom(ip, presencePort)
	conn, err := n.server.Dial(ctx, "udp", peer.String())
	if err != nil {
		return nil, fmt.Errorf("dial presence peer: %w", err)
	}
	defer conn.Close()
	stop := context.AfterFunc(ctx, func() { _ = conn.Close() })
	defer stop()
	packet, err := exchangePresenceWithRetry(ctx, conn, args.Packet, !args.Once)
	if err != nil {
		return nil, err
	}
	if !n.verifyPeer(ctx, snapshot, ip, args.PeerID) {
		return nil, errors.New("presence peer identity changed")
	}
	return packet, nil
}

// Keep late replies valid on the original socket. Normal scans only reach
// the first retry. Cold mobile paths get two more attempts within the budget.
func exchangePresence(ctx context.Context, conn net.Conn, request []byte) ([]byte, error) {
	return exchangePresenceWithRetry(ctx, conn, request, true)
}

func exchangePresenceWithRetry(ctx context.Context, conn net.Conn, request []byte, retry bool) ([]byte, error) {
	deadline, _ := ctx.Deadline()
	if err := conn.SetDeadline(deadline); err != nil {
		return nil, err
	}
	start := time.Now()
	retries := []time.Duration{240 * time.Millisecond, 800 * time.Millisecond, 1500 * time.Millisecond}
	if !retry {
		retries = nil
	}
	nextRead := func() time.Time {
		if len(retries) > 0 {
			if t := start.Add(retries[0]); t.Before(deadline) {
				return t
			}
		}
		return deadline
	}
	if err := conn.SetReadDeadline(nextRead()); err != nil {
		return nil, err
	}
	if _, err := conn.Write(request); err != nil {
		return nil, fmt.Errorf("write presence probe: %w", err)
	}
	packet := make([]byte, presenceSize+1)
	for {
		count, err := conn.Read(packet)
		if err != nil {
			var ne net.Error
			timeout := errors.Is(err, os.ErrDeadlineExceeded) || (errors.As(err, &ne) && ne.Timeout())
			if len(retries) > 0 && timeout && ctx.Err() == nil && time.Now().Before(deadline) {
				retries = retries[1:]
				if err := conn.SetReadDeadline(nextRead()); err != nil {
					return nil, err
				}
				if _, err := conn.Write(request); err != nil {
					return nil, fmt.Errorf("write presence retry: %w", err)
				}
				continue
			}
			if timeout || errors.Is(ctx.Err(), context.DeadlineExceeded) {
				return nil, errNoPresenceReply
			}
			return nil, fmt.Errorf("read presence reply: %w", err)
		}
		if !validPresence(packet[:count], 2) ||
			!bytes.Equal(packet[presenceKind+1:presenceNonceEnd], request[presenceKind+1:presenceNonceEnd]) {
			continue
		}
		return packet[:count], nil
	}
}

func validPresence(packet []byte, kind byte) bool {
	return len(packet) == presenceSize && string(packet[:presenceKind]) == presenceMagic &&
		packet[presenceKind] == kind
}
