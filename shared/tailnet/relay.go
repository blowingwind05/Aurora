// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"io"
	"math/rand/v2"
	"net"
	"net/netip"
	"sync"
	"time"

	"tailscale.com/tailcfg"
)

// The two halves forward the pinned Sunshine GameStream endpoints verbatim.
// In particular the web administration endpoint (base+1) is never exposed.
var gameStreamTCP = [...]int{0, -5, 21} // HTTP, pinned HTTPS, RTSP
var gameStreamUDP = [...]int{9, 10, 11} // video, ENet control, audio

var gameStreamLoopback = netip.AddrFrom4([4]byte{127, 0, 0, 1})
var gameStreamTailnet = netip.MustParsePrefix("100.64.0.0/10")

const (
	gameStreamDialTimeout = 5 * time.Second
	gameStreamUDPIdle     = 45 * time.Second
	gameStreamPeerLimit   = 32 // per listening port
	agentSidecarPort      = 43827
)

type gameStreamNode interface {
	TailscaleIPs() (netip.Addr, netip.Addr)
	Listen(network, address string) (net.Listener, error)
	ListenPacket(network, address string) (net.PacketConn, error)
	Dial(ctx context.Context, network, address string) (net.Conn, error)
}

// A controller relay is scoped to a single peer and one IPC lease.
// A host relay lives for as long as Aurora's bundled Sunshine is accepting connections.
type gameStreamRelay struct {
	BasePort    int
	AgentPort   int
	ctx         context.Context
	cancel      context.CancelFunc
	done        chan struct{}
	pairSources *gameStreamPairSources
}

func (r *gameStreamRelay) Close() error {
	r.cancel()
	<-r.done
	return nil
}

type relayDial func(context.Context, string, string) (net.Conn, error)

type gameStreamPairSources struct {
	identify func(netip.Addr) tailcfg.StableNodeID
	mu       sync.Mutex
	byPort   map[uint16]*gameStreamPairSource
}

type gameStreamPairSource struct {
	*net.TCPConn
	sources *gameStreamPairSources
	port    uint16
	peer    netip.Addr
	peerID  tailcfg.StableNodeID
}

func (s *gameStreamPairSources) track(conn net.Conn, peer netip.Addr, peerID tailcfg.StableNodeID) net.Conn {
	tcp, ok := conn.(*net.TCPConn)
	if !ok {
		return conn
	}
	local := tcp.LocalAddr().(*net.TCPAddr).AddrPort()
	if local.Addr().Unmap() != gameStreamLoopback || local.Port() == 0 {
		return conn
	}
	source := &gameStreamPairSource{TCPConn: tcp, sources: s, port: local.Port(), peer: peer, peerID: peerID}
	s.mu.Lock()
	s.byPort[source.port] = source
	s.mu.Unlock()
	return source
}

func (s *gameStreamPairSource) Close() error {
	s.sources.mu.Lock()
	if s.sources.byPort[s.port] == s {
		delete(s.sources.byPort, s.port)
	}
	s.sources.mu.Unlock()
	return s.TCPConn.Close()
}

func (r *gameStreamRelay) pairSource(port uint16) *gameStreamPairSource {
	if r.pairSources == nil || r.ctx.Err() != nil {
		return nil
	}
	r.pairSources.mu.Lock()
	defer r.pairSources.mu.Unlock()
	return r.pairSources.byPort[port]
}

type gameStreamBindings struct {
	agent net.Listener
	tcp   []net.Listener
	udp   []net.PacketConn
}

func (b *gameStreamBindings) close() {
	if b.agent != nil {
		b.agent.Close()
	}
	for _, listener := range b.tcp {
		listener.Close()
	}
	for _, socket := range b.udp {
		socket.Close()
	}
}

func startHostRelay(ctx context.Context, node gameStreamNode, basePort int,
	identifyPeer func(netip.Addr) tailcfg.StableNodeID,
) (*gameStreamRelay, error) {
	if identifyPeer == nil {
		return nil, errors.New("GameStream host requires a peer authorization callback")
	}
	localIP, _ := node.TailscaleIPs()
	if !gameStreamTailnet.Contains(localIP) {
		return nil, errors.New("GameStream host requires a ready tsnet IPv4 address")
	}
	if !validGameStreamBase(basePort) {
		return nil, fmt.Errorf("invalid GameStream base port %d", basePort)
	}
	if err := ctx.Err(); err != nil {
		return nil, err
	}

	bindings, err := bindGameStream(localIP, basePort, node.Listen, node.ListenPacket)
	if err != nil {
		return nil, err
	}
	dialer := &net.Dialer{}
	sources := &gameStreamPairSources{identify: identifyPeer, byPort: make(map[uint16]*gameStreamPairSource)}
	allowPeer := func(ip netip.Addr) bool { return identifyPeer(ip) != "" }
	return runGameStream(ctx, bindings, basePort, gameStreamLoopback, basePort, dialer.DialContext, allowPeer, sources)
}

// WhoIs authorizes the source node. Forward the untouched TLS stream to the
// companion in the Aurora host, which verifies the paired client on loopback too.
func startAgentHostRelay(parent context.Context, node gameStreamNode, port int,
	identifyPeer func(netip.Addr) tailcfg.StableNodeID,
) (*gameStreamRelay, error) {
	if identifyPeer == nil {
		return nil, errors.New("companion host requires a peer authorization callback")
	}
	localIP, _ := node.TailscaleIPs()
	if !gameStreamTailnet.Contains(localIP) {
		return nil, errors.New("companion host requires a ready tsnet IPv4 address")
	}
	if port <= 0 || port > 65535 {
		return nil, fmt.Errorf("invalid companion port %d", port)
	}
	if err := parent.Err(); err != nil {
		return nil, err
	}
	ln, err := node.Listen("tcp4", gameStreamAddress(localIP, port))
	if err != nil {
		return nil, fmt.Errorf("bind companion TCP %d: %w", port, err)
	}
	ctx, cancel := context.WithCancel(parent)
	relay := &gameStreamRelay{BasePort: port, ctx: ctx, cancel: cancel, done: make(chan struct{})}
	target := gameStreamAddress(gameStreamLoopback, port)
	dialer := &net.Dialer{}
	allowPeer := func(ip netip.Addr) bool { return identifyPeer(ip) != "" }
	var workers sync.WaitGroup
	workers.Go(func() {
		defer cancel()
		forwardGameStreamTCP(ctx, ln, target, dialer.DialContext, allowPeer, nil)
	})
	go func() {
		<-ctx.Done()
		_ = ln.Close()
		workers.Wait()
		close(relay.done)
	}()
	return relay, nil
}

func startControllerRelay(ctx context.Context, node gameStreamNode, peer netip.Addr, basePort int) (*gameStreamRelay, error) {
	// IPC must select this IP from the connected node's peers. Accept only a
	// literal tailnet IPv4 address here, and never let the client choose a target
	// via a packet, DNS name, or through the local listener.
	if !gameStreamTailnet.Contains(peer) || peer == netip.MustParseAddr("100.100.100.100") {
		return nil, errors.New("GameStream controller requires a tailnet IPv4 peer")
	}
	if !validGameStreamBase(basePort) {
		return nil, fmt.Errorf("invalid GameStream base port %d", basePort)
	}
	bindings, localBase, err := reserveLoopbackGameStream(ctx)
	if err != nil {
		return nil, err
	}
	// Optional for older hosts and when no additional local port is available.
	bindings.agent, _ = net.Listen("tcp4", gameStreamAddress(gameStreamLoopback, 0))
	return runGameStream(ctx, bindings, localBase, peer, basePort, node.Dial, func(ip netip.Addr) bool {
		return ip == gameStreamLoopback
	}, nil)
}

// Ephemeral allocation guarantees only one port. Nearby TCP or UDP ports
// can be reserved in blocks, so choose candidates across a wider range and
// let the kernel claim all of the required endpoints for each attempt.
func reserveLoopbackGameStream(ctx context.Context) (*gameStreamBindings, int, error) {
	const firstBase = 20000
	const baseCount = 10000
	var lastErr error
	for range 64 {
		if err := ctx.Err(); err != nil {
			return nil, 0, err
		}
		base := firstBase + rand.IntN(baseCount)
		bindings, err := bindGameStream(gameStreamLoopback, base, net.Listen, net.ListenPacket)
		if err == nil {
			return bindings, base, nil
		}
		lastErr = err
	}
	return nil, 0, fmt.Errorf("could not reserve a GameStream loopback port cluster: %w", lastErr)
}

func validGameStreamBase(port int) bool {
	return port > 5 && port <= 65535-21
}

func gameStreamAddress(ip netip.Addr, port int) string {
	return netip.AddrPortFrom(ip, uint16(port)).String()
}

func bindGameStream(ip netip.Addr, basePort int,
	listen func(string, string) (net.Listener, error),
	listenPacket func(string, string) (net.PacketConn, error),
) (*gameStreamBindings, error) {
	bindings := &gameStreamBindings{}
	for _, offset := range gameStreamTCP {
		address := gameStreamAddress(ip, basePort+offset)
		listener, err := listen("tcp4", address)
		if err != nil {
			bindings.close()
			return nil, fmt.Errorf("bind GameStream TCP %s: %w", address, err)
		}
		bindings.tcp = append(bindings.tcp, listener)
	}
	for _, offset := range gameStreamUDP {
		address := gameStreamAddress(ip, basePort+offset)
		socket, err := listenPacket("udp4", address)
		if err != nil {
			bindings.close()
			return nil, fmt.Errorf("bind GameStream UDP %s: %w", address, err)
		}
		bindings.udp = append(bindings.udp, socket)
	}
	return bindings, nil
}

func runGameStream(parent context.Context, bindings *gameStreamBindings, localBase int,
	target netip.Addr, targetBase int, dial relayDial, allowPeer func(netip.Addr) bool, pairSources *gameStreamPairSources,
) (*gameStreamRelay, error) {
	if err := parent.Err(); err != nil {
		bindings.close()
		return nil, err
	}
	ctx, cancel := context.WithCancel(parent)
	relay := &gameStreamRelay{BasePort: localBase, ctx: ctx, cancel: cancel, done: make(chan struct{}), pairSources: pairSources}
	var workers sync.WaitGroup
	if bindings.agent != nil {
		relay.AgentPort = bindings.agent.Addr().(*net.TCPAddr).Port
		workers.Go(func() {
			forwardGameStreamTCP(ctx, bindings.agent, gameStreamAddress(target, agentSidecarPort), dial, allowPeer, nil)
		})
	}
	for i, listener := range bindings.tcp {
		offset := gameStreamTCP[i]
		address := gameStreamAddress(target, targetBase+offset)
		var sources *gameStreamPairSources
		if offset == 0 {
			sources = pairSources
		}
		workers.Go(func() {
			defer cancel()
			forwardGameStreamTCP(ctx, listener, address, dial, allowPeer, sources)
		})
	}
	for i, socket := range bindings.udp {
		address := gameStreamAddress(target, targetBase+gameStreamUDP[i])
		workers.Go(func() {
			defer cancel()
			forwardGameStreamUDP(ctx, socket, address, dial, allowPeer)
		})
	}
	go func() {
		<-ctx.Done()
		bindings.close()
		workers.Wait()
		close(relay.done)
	}()
	return relay, nil
}

func forwardGameStreamTCP(parent context.Context, listener net.Listener, target string, dial relayDial,
	allowPeer func(netip.Addr) bool, pairSources *gameStreamPairSources,
) {
	ctx, cancel := context.WithCancel(parent)
	var workers sync.WaitGroup
	defer func() {
		cancel()
		workers.Wait()
	}()
	slots := make(chan struct{}, gameStreamPeerLimit)
	for {
		client, err := listener.Accept()
		if err != nil {
			return
		}
		remote, ok := client.RemoteAddr().(*net.TCPAddr)
		if !ok {
			client.Close()
			continue
		}
		peer := remote.AddrPort().Addr().Unmap()
		var peerID tailcfg.StableNodeID
		if pairSources != nil {
			peerID = pairSources.identify(peer)
			ok = peerID != ""
		} else {
			ok = allowPeer(peer)
		}
		if !ok {
			client.Close()
			continue
		}
		select {
		case slots <- struct{}{}:
			workers.Go(func() {
				defer func() { <-slots }()
				defer client.Close()
				dialContext, cancel := context.WithTimeout(ctx, gameStreamDialTimeout)
				trace := relayTrace(listener)
				if trace != nil {
					trace("accept", 0)
				}
				server, err := dial(dialContext, "tcp4", target)
				if trace != nil {
					if err != nil {
						trace("dial_failed", 0)
					} else {
						trace("connected", 0)
					}
				}
				cancel()
				if err == nil {
					// Publish the source port before copying any request bytes to Sunshine.
					if pairSources != nil {
						server = pairSources.track(server, peer, peerID)
					}
					spliceGameStreamTCPObserved(ctx, client, server, trace)
				}
			})
		default:
			client.Close()
		}
	}
}

func spliceGameStreamTCP(ctx context.Context, client, server net.Conn) {
	spliceGameStreamTCPObserved(ctx, client, server, nil)
}

func spliceGameStreamTCPObserved(ctx context.Context, client, server net.Conn, trace func(string, int)) {
	closeBoth := func() {
		client.Close()
		server.Close()
	}
	defer closeBoth()
	stop := context.AfterFunc(ctx, closeBoth)
	defer stop()

	copyStream := func(destination, source net.Conn, direction string) {
		var writer io.Writer = destination
		if trace != nil {
			writer = &observedWriter{Writer: destination, label: direction, trace: trace}
		}
		_, err := io.Copy(writer, source)
		if trace != nil {
			if err != nil {
				trace(direction+"_closed_error", 0)
			} else {
				trace(direction+"_eof", 0)
			}
		}
		if err == nil {
			if writer, ok := destination.(interface{ CloseWrite() error }); ok && writer.CloseWrite() == nil {
				return
			}
		}
		closeBoth()
	}
	var directions sync.WaitGroup
	directions.Go(func() { copyStream(server, client, "up") })
	copyStream(client, server, "down")
	directions.Wait()
}

// Audio/video start with Moonlight probes. Control starts with an ENet client
// connect. Keep each source IP:port pinned to a connected socket until idle so
// unsolicited replies after those probes reach the correct client.
func forwardGameStreamUDP(ctx context.Context, socket net.PacketConn, target string, dial relayDial,
	allowPeer func(netip.Addr) bool,
) {
	const connectingQueueLimit = 4
	type peerState struct {
		conn   net.Conn
		queued [][]byte
	}

	ctx, cancelAll := context.WithCancel(ctx)
	var workers sync.WaitGroup
	var mu sync.Mutex
	peers := make(map[netip.AddrPort]*peerState)
	defer func() {
		cancelAll()
		workers.Wait()
	}()
	forward := func(conn net.Conn, packet []byte) {
		conn.SetReadDeadline(time.Now().Add(gameStreamUDPIdle))
		conn.SetWriteDeadline(time.Now().Add(gameStreamDialTimeout))
		conn.Write(packet)
	}
	connectPeer := func(key netip.AddrPort, peer *peerState) {
		defer func() {
			mu.Lock()
			delete(peers, key)
			mu.Unlock()
		}()
		dialContext, cancel := context.WithTimeout(ctx, gameStreamDialTimeout)
		conn, err := dial(dialContext, "udp4", target)
		cancel()
		if err != nil {
			return
		}
		defer conn.Close()
		stop := context.AfterFunc(ctx, func() { conn.Close() })
		defer stop()

		// Preserve the first probe and keep later datagrams from overtaking it.
		for {
			mu.Lock()
			queued := peer.queued
			peer.queued = nil
			if len(queued) == 0 {
				peer.conn = conn
				mu.Unlock()
				break
			}
			mu.Unlock()
			if ctx.Err() != nil || !allowPeer(key.Addr().Unmap()) {
				return
			}
			for _, packet := range queued {
				forward(conn, packet)
			}
		}

		udp := net.UDPAddrFromAddrPort(key)
		reply := make([]byte, 65535)
		for {
			conn.SetReadDeadline(time.Now().Add(gameStreamUDPIdle))
			count, err := conn.Read(reply)
			if err != nil || !allowPeer(key.Addr().Unmap()) {
				return
			}
			if _, err := socket.WriteTo(reply[:count], udp); err != nil && ctx.Err() != nil {
				return
			}
		}
	}

	buffer := make([]byte, 65535)
	for {
		size, source, err := socket.ReadFrom(buffer)
		if err != nil {
			return
		}
		udp, ok := source.(*net.UDPAddr)
		if !ok || !allowPeer(udp.AddrPort().Addr().Unmap()) {
			continue
		}
		key := udp.AddrPort()
		mu.Lock()
		peer := peers[key]
		if peer == nil {
			if len(peers) == gameStreamPeerLimit {
				mu.Unlock()
				continue
			}
			peer = &peerState{}
			peers[key] = peer
			workers.Go(func() { connectPeer(key, peer) })
		}
		conn := peer.conn
		if conn == nil && len(peer.queued) < connectingQueueLimit {
			peer.queued = append(peer.queued, bytes.Clone(buffer[:size]))
		}
		mu.Unlock()
		if conn != nil {
			forward(conn, buffer[:size])
		}
	}
}
