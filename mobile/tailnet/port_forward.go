// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"context"
	"errors"
	"fmt"
	"io"
	"net"
	"net/netip"
	"sync"
	"sync/atomic"
	"time"
)

type PortForwardRuleStatus struct {
	ID                string `json:"id"`
	Label             string `json:"label"`
	DeviceName        string `json:"deviceName"`
	TargetHost        string `json:"targetHost"`
	RemotePort        uint16 `json:"remotePort"`
	LocalPort         uint16 `json:"localPort"`
	ViaTailnet        bool   `json:"viaTailnet"`
	ActiveConnections int32  `json:"activeConnections"`
	BytesTransferred  uint64 `json:"bytesTransferred"`
}

type activePortForward struct {
	meta      PortForwardRuleStatus
	listener  net.Listener
	cancel    context.CancelFunc
	done      chan struct{}
	activeCon atomic.Int32
	bytesXfer atomic.Uint64
}

func (pf *activePortForward) snapshot() PortForwardRuleStatus {
	st := pf.meta
	st.ActiveConnections = pf.activeCon.Load()
	st.BytesTransferred = pf.bytesXfer.Load()
	return st
}

func (pf *activePortForward) close() {
	pf.cancel()
	_ = pf.listener.Close()
	<-pf.done
}

type countWriter struct {
	counter *atomic.Uint64
}

func (cw countWriter) Write(p []byte) (int, error) {
	cw.counter.Add(uint64(len(p)))
	return len(p), nil
}

func (m *MobileTailnetManager) startPortForward(
	id, label, deviceName, targetHost string,
	remotePort, requestedLocalPort uint16,
) (PortForwardRuleStatus, error) {
	if remotePort == 0 {
		return PortForwardRuleStatus{}, errors.New("remotePort must be > 0")
	}
	ip, err := netip.ParseAddr(targetHost)
	if err != nil {
		return PortForwardRuleStatus{}, fmt.Errorf("targetHost must be a literal IP address: %w", err)
	}
	if ip.IsLoopback() || ip.IsUnspecified() {
		return PortForwardRuleStatus{}, errors.New("refusing to forward to loopback or unspecified target")
	}

	viaTailnet := gameStreamTailnet.Contains(ip)

	m.mu.Lock()
	if m.forwards == nil {
		m.forwards = make(map[string]*activePortForward)
	}
	if id == "" {
		id = newProfileID()
	}
	if existing, ok := m.forwards[id]; ok {
		delete(m.forwards, id)
		existing.close()
	}
	node := m.activeNode
	parentCtx := m.ctx
	customDial := m.customDialer
	m.mu.Unlock()

	var dialFn func(ctx context.Context, network, addr string) (net.Conn, error)
	if customDial != nil {
		dialFn = customDial
	} else if viaTailnet {
		if node == nil || node.server == nil {
			return PortForwardRuleStatus{}, errors.New("Tailscale node is not active for tailnet port forward")
		}
		snap := node.snapshot.Load()
		if snap == nil || snap.peers[ip] == "" {
			return PortForwardRuleStatus{}, errors.New("target tailnet IP is not an authorized peer of this account")
		}
		dialFn = node.server.Dial
	} else {
		d := &net.Dialer{Timeout: 5 * time.Second}
		dialFn = d.DialContext
	}

	bindAddr := fmt.Sprintf("127.0.0.1:%d", requestedLocalPort)
	ln, err := net.Listen("tcp4", bindAddr)
	if err != nil {
		return PortForwardRuleStatus{}, fmt.Errorf("bind local loopback %s: %w", bindAddr, err)
	}
	actualLocalPort := uint16(ln.Addr().(*net.TCPAddr).Port)

	ctx, cancel := context.WithCancel(parentCtx)
	pf := &activePortForward{
		meta: PortForwardRuleStatus{
			ID:         id,
			Label:      label,
			DeviceName: deviceName,
			TargetHost: ip.String(),
			RemotePort: remotePort,
			LocalPort:  actualLocalPort,
			ViaTailnet: viaTailnet,
		},
		listener: ln,
		cancel:   cancel,
		done:     make(chan struct{}),
	}

	remoteAddr := netip.AddrPortFrom(ip, remotePort).String()
	go func() {
		defer close(pf.done)
		var wg sync.WaitGroup
		for {
			clientConn, acceptErr := ln.Accept()
			if acceptErr != nil {
				break
			}
			// Strictly enforce loopback source
			if tcpAddr, ok := clientConn.RemoteAddr().(*net.TCPAddr); !ok || !tcpAddr.IP.IsLoopback() {
				_ = clientConn.Close()
				continue
			}
			wg.Add(1)
			go func(src net.Conn) {
				defer wg.Done()
				defer src.Close()
				pf.activeCon.Add(1)
				defer pf.activeCon.Add(-1)

				dialCtx, dialCancel := context.WithTimeout(ctx, 6*time.Second)
				dst, dErr := dialFn(dialCtx, "tcp", remoteAddr)
				dialCancel()
				if dErr != nil {
					return
				}
				defer dst.Close()

				doneCopy := make(chan struct{}, 2)
				cw := countWriter{counter: &pf.bytesXfer}
				go func() {
					_, _ = io.Copy(io.MultiWriter(dst, cw), src)
					doneCopy <- struct{}{}
				}()
				go func() {
					_, _ = io.Copy(io.MultiWriter(src, cw), dst)
					doneCopy <- struct{}{}
				}()
				select {
				case <-doneCopy:
				case <-ctx.Done():
				}
			}(clientConn)
		}
		wg.Wait()
	}()

	m.mu.Lock()
	if m.ctx.Err() != nil {
		m.mu.Unlock()
		pf.close()
		return PortForwardRuleStatus{}, errors.New("manager closed")
	}
	m.forwards[id] = pf
	m.mu.Unlock()

	return pf.snapshot(), nil
}

func (m *MobileTailnetManager) stopPortForward(id string) bool {
	m.mu.Lock()
	pf, ok := m.forwards[id]
	if ok {
		delete(m.forwards, id)
	}
	m.mu.Unlock()
	if ok && pf != nil {
		pf.close()
		return true
	}
	return false
}

func (m *MobileTailnetManager) closeAllPortForwardsLocked() {
	for id, pf := range m.forwards {
		delete(m.forwards, id)
		if pf != nil {
			pf.close()
		}
	}
}

func (m *MobileTailnetManager) listPortForwards() []PortForwardRuleStatus {
	m.mu.Lock()
	defer m.mu.Unlock()
	out := make([]PortForwardRuleStatus, 0, len(m.forwards))
	for _, pf := range m.forwards {
		out = append(out, pf.snapshot())
	}
	return out
}
