// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"bytes"
	"context"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"os"
	"path/filepath"
	"sync"

	"tailscale.com/envknob"
	"tailscale.com/ipn"
	"tailscale.com/ipn/ipnstate"
	"tailscale.com/logtail"
)

type AccountProfile struct {
	ID      string `json:"id"`
	Name    string `json:"name"`
	Login   string `json:"login"`
	Network string `json:"network"`
	Address string `json:"address"`
}

type accountStoreIndex struct {
	ActiveID string           `json:"activeId"`
	Profiles []AccountProfile `json:"profiles"`
}

type MobileTailnetManager struct {
	mu          sync.Mutex
	rootDir     string
	deviceModel string
	ctx         context.Context
	cancel      context.CancelFunc

	index        accountStoreIndex
	activeNode   *embeddedNode
	releaseDir   func()
	nodeStarter  func(ctx context.Context, dir string) *embeddedNode
	forwards     map[string]*activePortForward
	customDialer func(ctx context.Context, network, addr string) (net.Conn, error)
}

var (
	globalManagerMu sync.Mutex
	globalManager   *MobileTailnetManager
)

func sanitizeMobileEnv() {
	for _, name := range []string{
		"TS_AUTHKEY", "TS_CLIENT_ID", "TS_CLIENT_SECRET", "TS_ID_TOKEN",
		"TS_AUDIENCE", "TS_CONTROL_URL", "TSNET_FORCE_LOGIN",
	} {
		_ = os.Unsetenv(name)
	}
	envknob.SetNoLogsNoSupport()
	logtail.Disable()
}

func NewMobileTailnetManager(rootDir, deviceModel string) (*MobileTailnetManager, error) {
	if !filepath.IsAbs(rootDir) {
		return nil, errors.New("rootDir must be an absolute path")
	}
	cleanRoot := filepath.Clean(rootDir)
	if err := os.MkdirAll(filepath.Join(cleanRoot, "profiles"), 0700); err != nil {
		return nil, fmt.Errorf("create mobile tailnet root: %w", err)
	}
	_ = os.Chmod(cleanRoot, 0700)
	_ = os.Chmod(filepath.Join(cleanRoot, "profiles"), 0700)

	sanitizeMobileEnv()
	ctx, cancel := context.WithCancel(context.Background())
	m := &MobileTailnetManager{
		rootDir:     cleanRoot,
		deviceModel: deviceModel,
		ctx:         ctx,
		cancel:      cancel,
		nodeStarter: startNode,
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
		_ = m.saveIndexLocked()
	}
	if err := m.mountActiveNodeLocked(); err != nil {
		cancel()
		return nil, err
	}
	return m, nil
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
	var displayName, loginName, networkName, selfAddr string
	if profile, ok := status.User[status.Self.UserID]; ok {
		displayName = profile.DisplayName
		loginName = profile.LoginName
	}
	if status.CurrentTailnet != nil {
		networkName = status.CurrentTailnet.Name
	}
	if len(status.TailscaleIPs) > 0 {
		selfAddr = status.TailscaleIPs[0].String()
	}
	if displayName == "" {
		displayName = loginName
	}
	changed := false
	for i := range m.index.Profiles {
		if m.index.Profiles[i].ID == m.index.ActiveID {
			p := &m.index.Profiles[i]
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
	if changed {
		_ = m.saveIndexLocked()
	}
}

func (m *MobileTailnetManager) handleRPC(ctx context.Context, method string, params json.RawMessage) (any, error) {
	switch method {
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
		if m.index.ActiveID != args.ProfileID {
			m.index.ActiveID = args.ProfileID
			if err := m.saveIndexLocked(); err != nil {
				return nil, err
			}
			if err := m.mountActiveNodeLocked(); err != nil {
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
		id := newProfileID()
		label := args.Name
		if label == "" {
			label = fmt.Sprintf("账户 %d", len(m.index.Profiles)+1)
		}
		m.index.Profiles = append(m.index.Profiles, AccountProfile{
			ID:   id,
			Name: label,
		})
		m.index.ActiveID = id
		if err := m.saveIndexLocked(); err != nil {
			m.mu.Unlock()
			return nil, err
		}
		if err := m.mountActiveNodeLocked(); err != nil {
			m.mu.Unlock()
			return nil, err
		}
		node := m.activeNode
		m.mu.Unlock()

		var loginRes any
		if node != nil {
			loginRes, _ = node.handle(ctx, "login", json.RawMessage(`{}`))
		}
		return map[string]any{
			"profileId": id,
			"login":     loginRes,
		}, nil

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

	default:
		m.mu.Lock()
		node := m.activeNode
		m.mu.Unlock()
		if node == nil {
			return nil, errors.New("mobile tailnet node is not initialized")
		}
		res, err := node.handle(ctx, method, params)
		if err == nil && method == "status" {
			if st, ok := res.(*ipnstate.Status); ok {
				m.mu.Lock()
				m.syncAccountMetadataLocked(st)
				m.mu.Unlock()
			}
		}
		return res, err
	}
}

func (m *MobileTailnetManager) CallJSON(rawRequest string) string {
	var in bytes.Buffer
	in.WriteString(rawRequest)
	if len(rawRequest) == 0 || rawRequest[len(rawRequest)-1] != '\n' {
		in.WriteByte('\n')
	}
	var out bytes.Buffer
	_ = serveRPC(m.ctx, &in, &out, m.handleRPC)
	return out.String()
}
