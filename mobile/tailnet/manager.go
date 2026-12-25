// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"context"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"net"
	"net/netip"
	"net/url"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"sync"
	"time"

	"tailscale.com/envknob"
	"tailscale.com/ipn"
	"tailscale.com/ipn/ipnstate"
	"tailscale.com/logtail"
	"tailscale.com/net/tsaddr"
	"tailscale.com/util/dnsname"
)

// Keep only canonical public provider images, never arbitrary IdP URLs or signed query strings.
func accountAvatar(raw string) string {
	if len(raw) == 0 || len(raw) > 2048 {
		return ""
	}
	u, err := url.Parse(raw)
	if err != nil || u.Scheme != "https" || u.User != nil || u.Fragment != "" ||
		u.RawPath != "" || len(u.Path) <= 1 {
		return ""
	}
	switch u.Host {
	case "avatars.githubusercontent.com":
		id, ok := strings.CutPrefix(u.Path, "/u/")
		if !ok || id == "" || strings.Trim(id, "0123456789") != "" ||
			(u.RawQuery != "" && u.RawQuery != "v=4") {
			return ""
		}
	case "lh3.googleusercontent.com", "lh4.googleusercontent.com":
		if u.RawQuery != "" {
			return ""
		}
	default:
		return ""
	}
	return raw
}

type AccountProfile struct {
	AvatarURL string `json:"avatarUrl,omitempty"`
	ID        string `json:"id"`
	Name      string `json:"name"`
	Login     string `json:"login"`
	Network   string `json:"network"`
	Address   string `json:"address"`
}

type mobileNetInterface struct {
	Index     int      `json:"index"`
	Name      string   `json:"name"`
	MTU       int      `json:"mtu"`
	Up        bool     `json:"up"`
	Loopback  bool     `json:"loopback"`
	Addresses []string `json:"addresses"`
}

// Only Android supplies an OS-authorized physical network handle. It is
// process-local, never persisted and never sent to a peer.
type mobileNetworkSnapshot struct {
	DefaultInterface string               `json:"defaultInterface"`
	DefaultGateway   string               `json:"defaultGateway"`
	Interfaces       []mobileNetInterface `json:"interfaces"`
	DirectHandle     uint64               `json:"directNetworkHandle"`
	DirectInterface  string               `json:"directInterface"`
	DirectGateway    string               `json:"directGateway"`
}

func (s mobileNetworkSnapshot) udpRoute() (uint64, string, string) {
	if s.DirectHandle != 0 && s.DirectInterface != "" {
		for _, i := range s.Interfaces {
			if i.Name == s.DirectInterface && i.Up && !i.Loopback && len(i.Addresses) > 0 {
				return s.DirectHandle, s.DirectInterface, s.DirectGateway
			}
		}
	}
	return 0, s.DefaultInterface, s.DefaultGateway
}

type accountStoreIndex struct {
	ActiveID string           `json:"activeId"`
	Profiles []AccountProfile `json:"profiles"`
}

type MobileTailnetManager struct {
	mu      sync.RWMutex
	rootDir string
	ctx     context.Context
	cancel  context.CancelFunc

	events        *pathEvents
	metadataDirty bool
	index         accountStoreIndex
	activeNode    *embeddedNode
	discovery     *mobileDiscovery
	releaseDir    func()
	nodeStarter   func(ctx context.Context, dir string) *embeddedNode
	forwards      map[string]*activePortForward
	customDialer  func(ctx context.Context, network, addr string) (net.Conn, error)
}

var (
	globalManagerMu sync.RWMutex
	globalManager   *MobileTailnetManager
)

func sanitizeMobileEnv(cleanRoot string) {
	for _, name := range []string{
		"TS_AUTHKEY", "TS_CLIENT_ID", "TS_CLIENT_SECRET", "TS_ID_TOKEN",
		"TS_AUDIENCE", "TS_CONTROL_URL", "TSNET_FORCE_LOGIN",
	} {
		_ = os.Unsetenv(name)
	}
	logsDir := filepath.Join(cleanRoot, "logs")
	_ = os.MkdirAll(logsDir, 0700)
	_ = os.Setenv("TS_LOGS_DIR", logsDir)

	if runtime.GOOS == "android" || runtime.GOOS == "ios" {
		tmpDir := filepath.Join(cleanRoot, "tmp")
		cacheDir := filepath.Join(cleanRoot, "cache")
		configDir := filepath.Join(cleanRoot, "config")
		_ = os.MkdirAll(tmpDir, 0700)
		_ = os.MkdirAll(cacheDir, 0700)
		_ = os.MkdirAll(configDir, 0700)
		_ = os.Setenv("TMPDIR", tmpDir)
		if os.Getenv("HOME") == "" || os.Getenv("HOME") == "/" {
			_ = os.Setenv("HOME", cleanRoot)
		}
		if os.Getenv("XDG_CACHE_HOME") == "" {
			_ = os.Setenv("XDG_CACHE_HOME", cacheDir)
		}
		if os.Getenv("XDG_CONFIG_HOME") == "" {
			_ = os.Setenv("XDG_CONFIG_HOME", configDir)
		}
	}
	envknob.SetNoLogsNoSupport()
	logtail.Disable()
}

func NewMobileTailnetManager(rootDir, deviceModel string) (*MobileTailnetManager, error) {
	return newMobileTailnetManager(rootDir, deviceModel, time.Now())
}

func newMobileTailnetManager(rootDir, deviceModel string, started time.Time) (*MobileTailnetManager, error) {
	if !filepath.IsAbs(rootDir) {
		return nil, errors.New("rootDir must be an absolute path")
	}
	cleanRoot := filepath.Clean(rootDir)
	if err := os.MkdirAll(filepath.Join(cleanRoot, "profiles"), 0700); err != nil {
		return nil, fmt.Errorf("create mobile tailnet root: %w", err)
	}
	_ = os.Chmod(cleanRoot, 0700)
	_ = os.Chmod(filepath.Join(cleanRoot, "profiles"), 0700)

	sanitizeMobileEnv(cleanRoot)
	ctx, cancel := context.WithCancel(context.Background())
	m := &MobileTailnetManager{
		rootDir: cleanRoot,
		ctx:     ctx,
		cancel:  cancel,
	}
	m.nodeStarter = func(ctx context.Context, dir string) *embeddedNode {
		if runtime.GOOS == "android" {
			// A switched-out node may still log during shutdown. Bind its
			// callbacks to its own queue, never the replacement profile.
			q := newPathEvents(started)
			started = time.Time{}
			m.events = q
			return startLoggedNode(ctx, dir, mobileHostname(deviceModel), q.logf, q.startup)
		}
		return startNamedNode(ctx, dir, mobileHostname(deviceModel))
	}
	if err := m.loadIndexLocked(); err != nil {
		cancel()
		return nil, err
	}
	if m.index.ActiveID == "" {
		id := newProfileID()
		m.index.ActiveID = id
		m.index.Profiles = append(m.index.Profiles, AccountProfile{
			ID:   id,
			Name: "默认账户",
		})
		if err := m.saveIndexLocked(); err != nil {
			cancel()
			return nil, err
		}
	}
	if err := m.mountActiveNodeLocked(); err != nil {
		cancel()
		return nil, err
	}
	return m, nil
}

func mobileHostname(model string) string {
	label := dnsname.SanitizeLabel(model)
	if label == "" {
		label = "mobile"
	}
	return dnsname.SanitizeLabel("aurora-" + label)
}

func newProfileID() string {
	var raw [8]byte
	_, _ = rand.Read(raw[:])
	return "acct-" + hex.EncodeToString(raw[:])
}

func (m *MobileTailnetManager) indexPath() string {
	return filepath.Join(m.rootDir, "accounts.json")
}

func (m *MobileTailnetManager) profileDir(id string) string {
	return filepath.Join(m.rootDir, "profiles", filepath.Base(id))
}

func (m *MobileTailnetManager) loadIndexLocked() error {
	data, err := os.ReadFile(m.indexPath())
	if errors.Is(err, os.ErrNotExist) {
		m.index = accountStoreIndex{}
		return nil
	}
	if err != nil {
		return fmt.Errorf("read accounts.json: %w", err)
	}
	var parsed accountStoreIndex
	if err := json.Unmarshal(data, &parsed); err != nil {
		return fmt.Errorf("parse accounts.json: %w", err)
	}
	m.index = parsed
	return nil
}

func (m *MobileTailnetManager) saveIndexLocked() error {
	data, err := json.MarshalIndent(m.index, "", "  ")
	if err != nil {
		return err
	}
	tmp := m.indexPath() + ".tmp"
	if err := os.WriteFile(tmp, data, 0600); err != nil {
		return err
	}
	return os.Rename(tmp, m.indexPath())
}

func (m *MobileTailnetManager) unmountActiveNodeLocked() {
	m.resetDiscoveryLocked()
	m.closeAllPortForwardsLocked()
	if m.activeNode != nil {
		m.activeNode.close()
		m.activeNode = nil
	}
	if m.releaseDir != nil {
		m.releaseDir()
		m.releaseDir = nil
	}
}

func (m *MobileTailnetManager) mountActiveNodeLocked() error {
	m.unmountActiveNodeLocked()
	if m.index.ActiveID == "" {
		return errors.New("no active profile selected")
	}
	dir := m.profileDir(m.index.ActiveID)
	if err := os.MkdirAll(dir, 0700); err != nil {
		return err
	}
	_ = os.Chmod(dir, 0700)
	release, err := prepareStateDir(dir)
	if err != nil {
		return fmt.Errorf("prepare profile state dir: %w", err)
	}
	m.releaseDir = release
	if m.nodeStarter != nil {
		m.activeNode = m.nodeStarter(m.ctx, dir)
	}
	return nil
}

func (m *MobileTailnetManager) Close() {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.unmountActiveNodeLocked()
	m.cancel()
}

func (m *MobileTailnetManager) syncAccountMetadataLocked(status *ipnstate.Status) {
	if status == nil || status.BackendState != ipn.Running.String() || status.Self == nil {
		return
	}
	var displayName, loginName, networkName, selfAddr, avatar string
	if profile, ok := status.User[status.Self.UserID]; ok {
		displayName = profile.DisplayName
		loginName = profile.LoginName
		avatar = accountAvatar(profile.ProfilePicURL)
	}
	if status.CurrentTailnet != nil {
		networkName = status.CurrentTailnet.Name
	}
	for _, ip := range status.TailscaleIPs {
		if gameStreamTailnet.Contains(ip) {
			selfAddr = ip.String()
			break
		}
	}
	if displayName == "" {
		displayName = loginName
	}
	changed := false
	for i := range m.index.Profiles {
		if m.index.Profiles[i].ID == m.index.ActiveID {
			p := &m.index.Profiles[i]
			if p.AvatarURL != avatar {
				p.AvatarURL = avatar
				changed = true
			}
			if displayName != "" && p.Name != displayName {
				p.Name = displayName
				changed = true
			}
			if loginName != "" && p.Login != loginName {
				p.Login = loginName
				changed = true
			}
			if networkName != "" && p.Network != networkName {
				p.Network = networkName
				changed = true
			}
			if selfAddr != "" && p.Address != selfAddr {
				p.Address = selfAddr
				changed = true
			}
			break
		}
	}
	if changed || m.metadataDirty {
		err := m.saveIndexLocked()
		m.metadataDirty = err != nil
		if err != nil {
			log.Printf("persist tailnet profile metadata: %v", err)
		}
	}
}

// This is an in-process JNI diagnostic queue, never a remote RPC.
var relayEvents = make(chan relayEvent, 256)

func (m *MobileTailnetManager) handleRPC(ctx context.Context, method string, params json.RawMessage) (any, error) {
	switch method {
	case "trace-relay":
		if relayObserver.Load() == nil {
			var sink relaySink = func(e relayEvent) {
				select {
				case relayEvents <- e:
				default:
				}
			}
			relayObserver.Store(&sink)
		}
		batch := []relayEvent{}
		for len(batch) < cap(relayEvents) {
			select {
			case event := <-relayEvents:
				batch = append(batch, event)
			default:
				return batch, nil
			}
		}
		return batch, nil
	case "profiles":
		if err := decodeParams(params, &struct{}{}); err != nil {
			return nil, err
		}
		m.mu.Lock()
		defer m.mu.Unlock()
		copied := make([]AccountProfile, len(m.index.Profiles))
		copy(copied, m.index.Profiles)
		return map[string]any{
			"activeId": m.index.ActiveID,
			"profiles": copied,
		}, nil

	case "account-status", "status":
		m.mu.Lock()
		defer m.mu.Unlock()
		if m.activeNode == nil {
			return nil, errors.New("no active mobile node")
		}
		result, err := m.activeNode.handle(ctx, "status", params)
		if err != nil {
			return nil, err
		}
		st := result.(*ipnstate.Status)
		m.syncAccountMetadataLocked(st)
		peers := mobilePeers(st)
		m.observeDiscoveryLocked(st, peers)
		if method == "status" {
			return st, nil
		}
		status := map[string]any{
			"backendState": st.BackendState, "authUrl": st.AuthURL,
			"activeId": m.index.ActiveID, "profiles": slices.Clone(m.index.Profiles),
			"peers": peers,
		}
		if binding := takeUDPBinding(); binding != "" {
			status["udpEgress"] = binding
		}
		if m.events != nil {
			if !m.events.ready.Load() && st.BackendState == ipn.Running.String() {
				m.events.startup("startup_running", time.Time{})
				if m.activeNode.snapshot.Load() != nil {
					m.events.startup("startup_snapshot", time.Time{})
				}
			}
			status["pathEvents"] = m.events.drain(st)
		}
		return status, nil

	case "switch-profile":
		var args struct {
			ProfileID string `json:"profileId"`
		}
		if err := decodeParams(params, &args); err != nil {
			return nil, err
		}
		if args.ProfileID == "" {
			return nil, errors.New("switch-profile requires profileId")
		}
		m.mu.Lock()
		defer m.mu.Unlock()
		found := false
		for _, p := range m.index.Profiles {
			if p.ID == args.ProfileID {
				found = true
				break
			}
		}
		if !found {
			return nil, errors.New("requested profile does not exist")
		}
		if m.index.ActiveID != args.ProfileID || m.activeNode == nil {
			next := m.index
			next.ActiveID = args.ProfileID
			if err := m.activateProfileLocked(next); err != nil {
				return nil, err
			}
		}
		return map[string]string{"activeId": m.index.ActiveID}, nil

	case "add-profile":
		var args struct {
			Name string `json:"name"`
		}
		if err := decodeParams(params, &args); err != nil {
			return nil, err
		}
		m.mu.Lock()
		defer m.mu.Unlock()
		id := newProfileID()
		label := args.Name
		if label == "" {
			label = fmt.Sprintf("账户 %d", len(m.index.Profiles)+1)
		}
		next := accountStoreIndex{ActiveID: id, Profiles: append(slices.Clone(m.index.Profiles), AccountProfile{ID: id, Name: label})}
		if err := m.activateProfileLocked(next); err != nil {
			return nil, err
		}
		var loginRes any
		if m.activeNode != nil {
			var err error
			loginRes, err = m.activeNode.handle(ctx, "login", json.RawMessage("{}"))
			if err != nil {
				return nil, err
			}
		}
		return map[string]any{"profileId": id, "login": loginRes}, nil

	case "port-forward-start":
		var args struct {
			ID         string `json:"id"`
			Label      string `json:"label"`
			DeviceName string `json:"deviceName"`
			TargetHost string `json:"targetHost"`
			RemotePort uint16 `json:"remotePort"`
			LocalPort  uint16 `json:"localPort"`
		}
		if err := decodeParams(params, &args); err != nil {
			return nil, err
		}
		return m.startPortForward(args.ID, args.Label, args.DeviceName, args.TargetHost, args.RemotePort, args.LocalPort)

	case "port-forward-stop":
		var args struct {
			ID string `json:"id"`
		}
		if err := decodeParams(params, &args); err != nil {
			return nil, err
		}
		if args.ID == "" {
			return nil, errors.New("port-forward-stop requires id")
		}
		return map[string]bool{"stopped": m.stopPortForward(args.ID)}, nil

	case "port-forward-list":
		if err := decodeParams(params, &struct{}{}); err != nil {
			return nil, err
		}
		return map[string]any{"forwards": m.listPortForwards()}, nil

	case "update-network":
		var args mobileNetworkSnapshot
		if err := decodeParams(params, &args); err != nil {
			return nil, err
		}
		m.mu.Lock()
		defer m.mu.Unlock()
		handle, name, gateway := args.udpRoute()
		rebind := updateAndroidNetworkState(args.Interfaces, name, gateway, handle)
		if n := m.activeNode; n != nil {
			select {
			case <-n.ready:
				notifyNetworkChange(n, rebind)
			default:
				// The initial ConnectivityManager callback can race LocalClient startup.
				go func() {
					<-n.ready
					m.mu.RLock()
					defer m.mu.RUnlock()
					if m.activeNode == n {
						notifyNetworkChange(n, rebind)
					}
				}()
			}
		}
		return map[string]any{"updated": len(args.Interfaces)}, nil

	case "logout":
		m.mu.Lock()
		defer m.mu.Unlock()
		if m.activeNode == nil {
			return nil, errors.New("no active mobile node")
		}
		res, err := m.activeNode.handle(ctx, method, params)
		if err == nil {
			m.resetDiscoveryLocked()
			m.closeAllPortForwardsLocked()
		}
		return res, err

	case "presence", "presence-warm", "presence-prime":
		// A slow UDP peer must not serialize account polling or opening a stream.
		m.mu.RLock()
		node := m.activeNode
		discovery := m.discovery
		m.mu.RUnlock()
		if node == nil {
			return nil, errors.New("mobile tailnet node is not initialized")
		}
		probeCtx, cancel := context.WithCancel(ctx)
		defer cancel()
		stop := context.AfterFunc(node.ctx, cancel)
		defer stop()
		if discovery != nil && !discovery.wait(probeCtx, params) {
			return nil, ctx.Err()
		}
		budget := 650 * time.Millisecond
		if method != "presence" {
			budget = 2100 * time.Millisecond
		}
		var prepare func(context.Context, netip.Addr)
		var path string
		var elapsed int64
		if method == "presence-prime" {
			prepare = func(ctx context.Context, ip netip.Addr) {
				start := time.Now()
				path = primePath(ctx, node.client, ip)
				elapsed = time.Since(start).Milliseconds()
			}
		}
		res, err := node.probePresence(probeCtx, params, budget, prepare)
		m.mu.RLock()
		current := m.activeNode == node && node.ctx.Err() == nil
		m.mu.RUnlock()
		if current && method == "presence-prime" && (err == nil || errors.Is(err, errNoPresenceReply)) {
			return map[string]any{"packet": res, "path": path, "ms": elapsed}, nil
		}
		if !current || errors.Is(err, errNoPresenceReply) {
			return nil, nil
		}
		return res, err
	default:
		m.mu.RLock()
		defer m.mu.RUnlock()
		if m.activeNode == nil {
			return nil, errors.New("mobile tailnet node is not initialized")
		}
		return m.activeNode.handle(ctx, method, params)
	}
}

// Caller holds m.mu and has observed n.ready, so Sys is initialized and
// cannot be torn down by a concurrent profile switch.
func notifyNetworkChange(n *embeddedNode, rebind bool) {
	if n.startErr == nil {
		if mon, ok := n.server.Sys().NetMon.GetOK(); ok {
			mon.InjectEvent()
		}
		// Switching VPN policy or renewing a Network can leave both the
		// interface name and addresses unchanged. netmon treats that as minor.
		if rebind {
			if conn, ok := n.server.Sys().MagicSock.GetOK(); ok {
				conn.Rebind()
				conn.ReSTUN("android-network-handle")
			}
		}
	}
}

func (m *MobileTailnetManager) activateProfileLocked(next accountStoreIndex) error {
	if err := m.ctx.Err(); err != nil {
		return err
	}
	previous := m.index
	m.index = next
	err := m.mountActiveNodeLocked()
	if err == nil {
		err = m.saveIndexLocked()
	}
	if err != nil {
		m.index = previous
		return errors.Join(err, m.mountActiveNodeLocked())
	}
	return nil
}

type mobilePeer struct {
	ID       string     `json:"id"`
	Hostname string     `json:"hostname"`
	IP       netip.Addr `json:"ipv4"`
	Online   bool       `json:"online"`
	OS       string     `json:"os"`
	LAN      string     `json:"lan,omitempty"`
}

// CurAddr is the path currently in use, not a list of advertised endpoints.
// Clients must verify the host certificate and UUID before saving this hint.
func mobileLANHint(endpoint string) string {
	addr, err := netip.ParseAddrPort(endpoint)
	if err != nil || addr.Port() == 0 {
		return ""
	}
	ip := addr.Addr().Unmap()
	if !ip.Is4() || !ip.IsPrivate() {
		return ""
	}
	return ip.String()
}

// The Android relays require IPv4. Advertise only endpoints from the same
// authorization policy used by presence, open, pair-open and inbound traffic.
func mobilePeers(st *ipnstate.Status) []mobilePeer {
	peers := []mobilePeer{}
	snapshot := snapshotFromStatus(st)
	if snapshot == nil {
		return peers
	}
	for _, key := range st.Peers() {
		p := st.Peer[key]
		if p == nil || p.ID == "" {
			continue
		}
		for _, ip := range p.TailscaleIPs {
			if snapshot.peers[ip] == p.ID && tsaddr.IsTailscaleIPv4(ip) && ip != tsaddr.TailscaleServiceIP() {
				peer := mobilePeer{ID: string(p.ID), Hostname: p.HostName, IP: ip, Online: p.Online, OS: p.OS}
				if p.Online {
					peer.LAN = mobileLANHint(p.CurAddr)
				}
				peers = append(peers, peer)
				break
			}
		}
	}
	return peers
}

func (m *MobileTailnetManager) CallJSON(rawRequest string) string {
	// JNI passes exactly one request. EOF in the desktop pipe protocol means
	// the caller disconnected and cancels any outstanding presence workers.
	request, err := parseRPCRequest([]byte(rawRequest))
	var result any
	if err == nil {
		result, err = m.handleRPC(m.ctx, request.Method, request.Params)
	}
	data, err := json.Marshal(makeRPCResponse(request, result, err))
	if err != nil {
		data, _ = json.Marshal(makeRPCResponse(request, nil, err))
	}
	return string(data)
}
