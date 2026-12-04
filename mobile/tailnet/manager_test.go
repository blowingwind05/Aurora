// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"context"
	"encoding/json"
	"io"
	"net"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestMobileMultiProfileLifecycle(t *testing.T) {
	root := filepath.Join(t.TempDir(), "tailnet-mobile")
	mgr := &MobileTailnetManager{
		rootDir:     root,
		deviceModel: "Pixel-Aurora",
		ctx:         context.Background(),
		cancel:      func() {},
		nodeStarter: nil, // unit test profile switching without opening tsnet network sockets
	}
	mgr.index.ActiveID = "acct-one"
	mgr.index.Profiles = []AccountProfile{
		{ID: "acct-one", Name: "林小满", Login: "xiaoman@github", Network: "aurora-demo", Address: "100.100.0.18"},
	}
	if err := mgr.mountActiveNodeLocked(); err != nil {
		t.Fatalf("mount initial profile: %v", err)
	}
	defer mgr.unmountActiveNodeLocked()

	// 1. List profiles via JSON-RPC
	respRaw := mgr.CallJSON(`{"id":1,"method":"profiles","params":{}}`)
	var resp struct {
		OK     bool `json:"ok"`
		Result struct {
			ActiveID string           `json:"activeId"`
			Profiles []AccountProfile `json:"profiles"`
		} `json:"result"`
	}
	if err := json.Unmarshal([]byte(strings.TrimSpace(respRaw)), &resp); err != nil || !resp.OK {
		t.Fatalf("profiles RPC failed: %v (%s)", err, respRaw)
	}
	if resp.Result.ActiveID != "acct-one" || len(resp.Result.Profiles) != 1 {
		t.Fatalf("unexpected profiles: %+v", resp.Result)
	}

	// 2. Add second profile and verify activeId switches
	addRaw := mgr.CallJSON(`{"id":2,"method":"add-profile","params":{"name":"周青"}}`)
	var addResp struct {
		OK     bool `json:"ok"`
		Result struct {
			ProfileID string `json:"profileId"`
		} `json:"result"`
	}
	if err := json.Unmarshal([]byte(strings.TrimSpace(addRaw)), &addResp); err != nil || !addResp.OK {
		t.Fatalf("add-profile RPC failed: %v (%s)", err, addRaw)
	}
	if addResp.Result.ProfileID == "" || addResp.Result.ProfileID == "acct-one" {
		t.Fatalf("invalid new profile ID: %s", addResp.Result.ProfileID)
	}

	// 3. Switch back to first profile
	swRaw := mgr.CallJSON(`{"id":3,"method":"switch-profile","params":{"profileId":"acct-one"}}`)
	if !strings.Contains(swRaw, `"ok":true`) || !strings.Contains(swRaw, `"acct-one"`) {
		t.Fatalf("switch-profile failed: %s", swRaw)
	}

	// 4. End-to-end Loopback Port-Forwarding via customDialer
	backendLn, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("backend listen: %v", err)
	}
	defer backendLn.Close()
	go func() {
		conn, err := backendLn.Accept()
		if err != nil {
			return
		}
		defer conn.Close()
		_, _ = io.Copy(conn, conn)
	}()

	mgr.customDialer = func(ctx context.Context, network, _ string) (net.Conn, error) {
		var d net.Dialer
		return d.DialContext(ctx, "tcp4", backendLn.Addr().String())
	}

	pfStartRaw := mgr.CallJSON(`{"id":4,"method":"port-forward-start","params":{"id":"pf-vite","label":"Vite Dev","deviceName":"书房主机","targetHost":"100.100.0.36","remotePort":5173,"localPort":0}}`)
	var pfResp struct {
		OK     bool                  `json:"ok"`
		Result PortForwardRuleStatus `json:"result"`
	}
	if err := json.Unmarshal([]byte(strings.TrimSpace(pfStartRaw)), &pfResp); err != nil || !pfResp.OK {
		t.Fatalf("port-forward-start failed: %v (%s)", err, pfStartRaw)
	}
	if pfResp.Result.LocalPort == 0 || !pfResp.Result.ViaTailnet {
		t.Fatalf("unexpected port forward status: %+v", pfResp.Result)
	}

	client, err := net.DialTimeout("tcp4", (&net.TCPAddr{IP: net.IPv4(127, 0, 0, 1), Port: int(pfResp.Result.LocalPort)}).String(), 2*time.Second)
	if err != nil {
		t.Fatalf("dial local tunnel: %v", err)
	}
	payload := "AURORA_TUNNEL_PING_2026"
	if _, err := client.Write([]byte(payload)); err != nil {
		t.Fatalf("write tunnel: %v", err)
	}
	echo := make([]byte, len(payload))
	if _, err := io.ReadFull(client, echo); err != nil || string(echo) != payload {
		t.Fatalf("echo mismatch: %v (%q)", err, string(echo))
	}
	_ = client.Close()

	listRaw := mgr.CallJSON(`{"id":5,"method":"port-forward-list","params":{}}`)
	if !strings.Contains(listRaw, `"pf-vite"`) {
		t.Fatalf("port-forward-list missing pf-vite: %s", listRaw)
	}
	stopRaw := mgr.CallJSON(`{"id":6,"method":"port-forward-stop","params":{"id":"pf-vite"}}`)
	if !strings.Contains(stopRaw, `"stopped":true`) {
		t.Fatalf("port-forward-stop failed: %s", stopRaw)
	}
}
