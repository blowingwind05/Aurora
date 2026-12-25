// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"net"
	"net/http"
	"net/netip"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"tailscale.com/client/local"
	"tailscale.com/ipn/ipnstate"
	"tailscale.com/tailcfg"
	"tailscale.com/types/key"
	"tailscale.com/types/views"
)

func TestUDPRouteFollowsEligibleNetworkOnly(t *testing.T) {
	s := mobileNetworkSnapshot{
		DefaultInterface: "tun0", DefaultGateway: "10.0.0.1",
		DirectHandle: 0x1234000000, DirectInterface: "wlan0", DirectGateway: "192.168.1.1",
		Interfaces: []mobileNetInterface{{Name: "wlan0", Up: true, Addresses: []string{"192.168.1.10/24"}}},
	}
	if h, name, gateway := s.udpRoute(); h != s.DirectHandle || name != "wlan0" || gateway != s.DirectGateway {
		t.Fatal("missing physical route")
	}
	for _, change := range []func(*mobileNetworkSnapshot){
		func(n *mobileNetworkSnapshot) { n.DirectHandle = 0 },
		func(n *mobileNetworkSnapshot) { n.DirectInterface = "gone" },
		func(n *mobileNetworkSnapshot) { n.Interfaces[0].Up = false },
		func(n *mobileNetworkSnapshot) { n.Interfaces[0].Loopback = true },
		func(n *mobileNetworkSnapshot) { n.Interfaces[0].Addresses = nil },
	} {
		n := s
		n.Interfaces = append([]mobileNetInterface(nil), s.Interfaces...)
		change(&n)
		if h, name, gateway := n.udpRoute(); h != 0 || name != s.DefaultInterface || gateway != s.DefaultGateway {
			t.Fatal("an absent or stale route must use the system network")
		}
	}
}

func TestMobileMultiProfileLifecycle(t *testing.T) {
	root := filepath.Join(t.TempDir(), "tailnet-mobile")
	mgr := &MobileTailnetManager{
		rootDir:     root,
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

	netRaw := mgr.CallJSON(`{"id":7,"method":"update-network","params":{"defaultInterface":"wlan0","defaultGateway":"192.168.31.1","interfaces":[{"index":1,"name":"wlan0","mtu":1500,"up":true,"loopback":false,"addresses":["192.168.31.165/24"]}]}}`)
	if !strings.Contains(netRaw, `"ok":true`) || !strings.Contains(netRaw, `"updated":1`) {
		t.Fatalf("update-network failed: %s", netRaw)
	}
}

type testTransport func(*http.Request) (*http.Response, error)

func TestClosedManagerRejectsProfileActivation(t *testing.T) {
	ctx, cancel := context.WithCancel(t.Context())
	m := MobileTailnetManager{ctx: ctx, cancel: cancel, rootDir: t.TempDir()}
	m.Close()
	reply := m.CallJSON(`{"id":1,"method":"add-profile","params":{"name":"late"}}`)
	if !strings.Contains(reply, `"ok":false`) || m.releaseDir != nil || len(m.index.Profiles) != 0 {
		t.Fatal("a late RPC activated a closed manager", reply)
	}
}

func (f testTransport) RoundTrip(r *http.Request) (*http.Response, error) { return f(r) }

func TestSinglePresenceCallKeepsWhoIsAlive(t *testing.T) {
	ip := netip.MustParseAddr("100.65.1.2")
	var checked bool
	node := &embeddedNode{ctx: t.Context(), client: &local.Client{OmitAuth: true, Transport: testTransport(func(r *http.Request) (*http.Response, error) {
		if r.URL.Path != "/localapi/v0/whois" {
			t.Fatal(r.URL.Path)
		}
		select {
		case <-r.Context().Done():
			t.Fatal("JNI call cancelled an in-flight WhoIs")
		case <-time.After(10 * time.Millisecond):
		}
		checked = true
		return nil, errors.New("simulate unavailable identity")
	})}}
	node.snapshot.Store(&nodeSnapshot{peers: map[netip.Addr]tailcfg.StableNodeID{ip: "peer"}})
	m := MobileTailnetManager{ctx: t.Context(), activeNode: node}
	packet := make([]byte, presenceSize)
	copy(packet, presenceMagic)
	packet[presenceKind] = 1
	req, _ := json.Marshal(map[string]any{"id": 1, "method": "presence", "params": map[string]any{"address": ip.String(), "peerId": "peer", "packet": packet}})
	result := m.CallJSON(string(req))
	if !checked || !strings.Contains(result, "not an untagged device") {
		t.Fatal(result)
	}
}

func TestAndroidDiscoveryUsesRelayPolicy(t *testing.T) {
	const owner = 1234
	ip := netip.MustParseAddr("100.65.1.2")
	st := &ipnstate.Status{BackendState: "Running", Self: &ipnstate.PeerStatus{ID: "self", UserID: owner},
		CurrentTailnet: &ipnstate.TailnetStatus{}, TailscaleIPs: []netip.Addr{netip.MustParseAddr("100.65.1.1")}}
	tags := views.SliceOf([]string{"tag:server"})
	for _, tc := range []struct {
		name string
		p    ipnstate.PeerStatus
		want int
	}{
		{"peer", ipnstate.PeerStatus{ID: "peer", UserID: owner}, 1},
		{"self", ipnstate.PeerStatus{ID: "self", UserID: owner}, 0},
		{"owner", ipnstate.PeerStatus{ID: "peer", UserID: 4321}, 0},
		{"sharee", ipnstate.PeerStatus{ID: "peer", UserID: owner, ShareeNode: true}, 0},
		{"sharer", ipnstate.PeerStatus{ID: "peer", UserID: owner, AltSharerUserID: 4321}, 0},
		{"tags", ipnstate.PeerStatus{ID: "peer", UserID: owner, Tags: &tags}, 0},
		{"no-id", ipnstate.PeerStatus{UserID: owner}, 0},
	} {
		tc.p.TailscaleIPs = []netip.Addr{netip.MustParseAddr("fd7a:115c:a1e0::1"), ip}
		st.Peer = map[key.NodePublic]*ipnstate.PeerStatus{key.NodePublic{}: &tc.p}
		got := mobilePeers(st)
		if len(got) != tc.want || (len(got) > 0 && got[0].IP != ip) {
			t.Errorf("%s: %+v", tc.name, got)
		}
	}
	if mobileHostname("PLB110") != "aurora-plb110" || mobileHostname("...") != "aurora-mobile" {
		t.Fatal("mobile hostname")
	}
}

func TestMobileLANHint(t *testing.T) {
	for input, want := range map[string]string{
		"192.168.2.7:41641":       "192.168.2.7",
		"[::ffff:10.5.2.9]:41641": "10.5.2.9",
		"100.89.12.9:41641":       "", "127.0.0.1:41641": "", "198.51.100.8:41641": "",
		"[fd7a:115c:a1e0::1]:41641": "", "192.168.2.7:0": "", "": "",
	} {
		if got := mobileLANHint(input); got != want {
			t.Errorf("hint for %q = %q, want %q", input, got, want)
		}
	}
}

func TestAccountStatusThroughBrowserLogin(t *testing.T) {
	ready := make(chan struct{})
	close(ready)
	st := ipnstate.Status{BackendState: "NeedsLogin", AuthURL: "https://login.tailscale.com/a/test"}
	node := &embeddedNode{ready: ready, wantsLogin: true, client: &local.Client{
		OmitAuth: true, Transport: testTransport(func(r *http.Request) (*http.Response, error) {
			if r.URL.Path != "/localapi/v0/status" {
				t.Fatal(r.URL.Path)
			}
			wire, err := json.Marshal(st)
			if err != nil {
				t.Fatal(err)
			}
			return &http.Response{StatusCode: 200, Header: make(http.Header), Body: io.NopCloser(strings.NewReader(string(wire)))}, nil
		}),
	}}
	const profile = "acct-local"
	m := MobileTailnetManager{ctx: t.Context(), activeNode: node, rootDir: t.TempDir(),
		index: accountStoreIndex{ActiveID: profile, Profiles: []AccountProfile{{ID: profile}}}}
	for _, state := range []string{"NeedsLogin", "Starting", "Running"} {
		st.BackendState = state
		if state == "Running" {
			st.Self = &ipnstate.PeerStatus{ID: "node-different-from-profile", UserID: 42}
			st.TailscaleIPs = []netip.Addr{netip.MustParseAddr("fd7a:115c:a1e0::1"), netip.MustParseAddr("100.64.0.1")}
			st.CurrentTailnet = &ipnstate.TailnetStatus{Name: "mesh"}
			st.User = map[tailcfg.UserID]tailcfg.UserProfile{42: {DisplayName: "Alice", LoginName: "alice@example.org", ProfilePicURL: "https://avatars.githubusercontent.com/u/123?v=4"}}
			node.loginErr = errors.New("late error from queued login")
		}
		var res struct {
			OK     bool
			Result struct {
				BackendState, AuthURL, ActiveID string
				Profiles                        []AccountProfile
			}
		}
		raw := m.CallJSON(`{"id":3,"method":"account-status"}`)
		if err := json.Unmarshal([]byte(raw), &res); err != nil || !res.OK {
			t.Fatal(raw, err)
		}
		out := res.Result
		if out.BackendState != state || out.ActiveID != profile || len(out.Profiles) != 1 || out.Profiles[0].ID != profile {
			t.Fatal(raw)
		}
		if (out.AuthURL != "") != (state == "NeedsLogin") || (node.snapshot.Load() != nil) != (state == "Running") {
			t.Fatal(raw)
		}
	}
	data, err := os.ReadFile(m.indexPath())
	if err != nil || !strings.Contains(string(data), "100.64.0.1") || m.index.Profiles[0].AvatarURL != "https://avatars.githubusercontent.com/u/123?v=4" || m.index.Profiles[0].Name != "Alice" || node.wantsLogin {
		t.Fatal("profile not synchronized", err)
	}
}

func TestAvatarProviders(t *testing.T) {
	for _, bad := range []string{"http://avatars.githubusercontent.com/u/2", "https://avatars.githubusercontent.com.evil/u/1", "https://avatars.githubusercontent.com/u/2?token=example", "https://localhost/foo", "https://user@lh3.googleusercontent.com/a"} {
		if accountAvatar(bad) != "" {
			t.Fatal("unexpected avatar origin")
		}
	}
	for _, good := range []string{"https://avatars.githubusercontent.com/u/123?v=4", "https://lh3.googleusercontent.com/a/picture"} {
		if accountAvatar(good) != good {
			t.Fatal("missing avatar")
		}
	}
}

func TestMobileRelayDiagnosticCounters(t *testing.T) {
	listener, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer listener.Close()
	manager := &MobileTailnetManager{}
	defer relayObserver.Store(nil)
	request := `{"id":1,"method":"trace-relay","params":{}}`
	if response := manager.CallJSON(request); !strings.Contains(response, `"ok":true`) {
		t.Fatal(response)
	}
	send := relayTrace(listener)
	if send == nil {
		t.Fatal("missing trace receiver")
	}
	writer := &observedWriter{Writer: io.Discard, label: "up", trace: send}
	if _, err := writer.Write([]byte("private")); err != nil {
		t.Fatal(err)
	}
	response := manager.CallJSON(request)
	if !strings.Contains(response, `"Bytes":7`) || !strings.Contains(response, `"Event":"up"`) || strings.Contains(response, "private") {
		t.Fatal(response)
	}
	if strings.Contains(manager.CallJSON(request), `"Bytes"`) {
		t.Fatal("event returned twice")
	}
}
