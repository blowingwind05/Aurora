// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"context"
	"encoding/json"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"tailscale.com/envknob"
	"tailscale.com/ipn"
	"tailscale.com/ipn/ipnstate"
	"tailscale.com/ipn/store/mem"
	"tailscale.com/net/netns"
	"tailscale.com/tsnet"
	"tailscale.com/tstest/integration"
	"tailscale.com/tstest/integration/testcontrol"
	"tailscale.com/types/logger"
)

func TestStartupEventsPrivateAndOnce(t *testing.T) {
	q := newPathEvents(time.Now().Add(-11 * time.Second))
	st := &ipnstate.Status{}
	q.logf("control: RegisterReq: onode=%v node=%v", "secret", "100.64.0.1")
	q.logf("control: RegisterReq: got response; secret", "secret")
	q.logf("control: [v1] mapRoutine: netmap received: loggedIn=%v", false)
	q.logf("Switching ipn state %v -> %v", ipn.NoState, ipn.Starting)
	batch := q.drain(st)
	data, _ := json.Marshal(batch)
	if len(batch) != 4 || batch[0].AgeMs < 11000 || *batch[1].DurationMs < 11000 ||
		batch[2].Event != "startup_register" || batch[3].Event != "startup_reply" ||
		strings.Contains(string(data), "secret") || strings.Contains(string(data), "100.64.") {
		t.Fatal(string(data))
	}
	q.logf("control: RegisterReq: onode=%v", "secret")
	q.startup("startup_snapshot", time.Time{})
	q.logf("control: doLogin(regen=%v)", true)
	q.logf("Sending handshake initiation")
	batch = q.drain(st)
	if len(batch) != 2 || batch[0].Event != "startup_snapshot" || batch[1].Event != "wg_start" ||
		batch[1].ElapsedMs != nil || len(q.drain(st)) != 0 {
		t.Fatal(batch)
	}
}

// Use a loopback control plane so a Tailscale log-format change cannot
// silently remove the distinction between local startup and network delay.
func TestStartupLocalControl(t *testing.T) {
	envknob.SetNoLogsNoSupport()
	t.Setenv("NO_PROXY", "*")
	netns.SetEnabled(false)
	t.Cleanup(func() { netns.SetEnabled(true) })
	control := &testcontrol.Server{
		DERPMap: integration.RunDERPAndSTUN(t, logger.Discard, "127.0.0.1"),
		Logf:    logger.Discard,
	}
	control.HTTPTestServer = httptest.NewServer(control)
	defer control.HTTPTestServer.Close()
	dir := t.TempDir()
	ctx, cancel := context.WithTimeout(t.Context(), 15*time.Second)
	defer cancel()
	q := newPathEvents(time.Now())
	n := &embeddedNode{
		ctx: ctx, cancel: cancel, done: make(chan struct{}), ready: make(chan struct{}),
		server: &tsnet.Server{Dir: dir, Hostname: "startup-test", ControlURL: control.HTTPTestServer.URL,
			Logf: q.logf, UserLogf: logger.Discard},
	}
	m := &MobileTailnetManager{activeNode: n, events: q, ctx: ctx}
	n.openStore(dir, q.startup)
	if n.startErr != nil {
		t.Fatal(n.startErr)
	}
	// Keep the test identity ephemeral. The real store open above exercises
	// startup without depending on Windows ReplaceFile during registration.
	n.server.Ephemeral = true
	n.server.Store = new(mem.Store)
	go func() {
		defer close(n.done)
		n.runBackend(q.startup)
	}()
	defer m.unmountActiveNodeLocked()
	seen := map[string]int64{}
	for ctx.Err() == nil {
		res, err := m.handleRPC(ctx, "account-status", json.RawMessage("{}"))
		if err != nil {
			t.Fatal(err)
		}
		for _, e := range res.(map[string]any)["pathEvents"].([]pathEvent) {
			if e.ElapsedMs == nil {
				continue
			}
			if _, dup := seen[e.Event]; dup || e.Peer != "" || *e.ElapsedMs < 0 {
				t.Fatal(e.Event)
			}
			seen[e.Event] = *e.ElapsedMs
			if (e.Event == "startup_store" || e.Event == "startup_client") && e.DurationMs == nil {
				t.Fatal("missing duration", e.Event)
			}
		}
		if q.ready.Load() {
			break
		}
		time.Sleep(10 * time.Millisecond)
	}
	t.Log(seen)
	for _, key := range []string{"startup_begin", "startup_node", "startup_store", "startup_client",
		"startup_control", "startup_register", "startup_reply", "startup_netmap", "startup_running", "startup_snapshot"} {
		if _, ok := seen[key]; !ok {
			t.Errorf("missing %s", key)
		}
	}
}
