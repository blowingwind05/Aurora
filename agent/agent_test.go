package agent

import (
	"bufio"
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"fmt"
	"io"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"reflect"
	"runtime"
	"strings"
	"sync"
	"testing"
	"time"
)

type rpcClient struct {
	connection net.Conn
	reader     *bufio.Reader
	auth       string
	sequence   int
}

type wireResponse struct {
	JSONRPC string          `json:"jsonrpc"`
	ID      json.RawMessage `json:"id"`
	Result  json.RawMessage `json:"result"`
	Error   *RPCError       `json:"error"`
}

func startTestServer(test *testing.T, configure func(*Config)) *Server {
	test.Helper()
	config := Config{ListenAddr: "127.0.0.1:0", ShareRootDir: test.TempDir(), AuthToken: "test-token", ClipboardProvider: &MemoryClipboard{}}
	if configure != nil {
		configure(&config)
	}
	server, err := NewServer(config)
	if err != nil {
		test.Fatal(err)
	}
	if err := server.Start(); err != nil {
		server.Close()
		test.Fatal(err)
	}
	test.Cleanup(func() {
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		defer cancel()
		if err := server.Shutdown(ctx); err != nil {
			test.Error(err)
		}
	})
	return server
}

func connect(test *testing.T, server *Server, auth string) *rpcClient {
	test.Helper()
	connection, err := net.DialTimeout("tcp", server.Addr().String(), 3*time.Second)
	if err != nil {
		test.Fatal(err)
	}
	test.Cleanup(func() { connection.Close() })
	return &rpcClient{connection: connection, reader: bufio.NewReader(connection), auth: auth}
}

func (client *rpcClient) call(test *testing.T, method string, params any) wireResponse {
	test.Helper()
	client.sequence++
	request := map[string]any{"jsonrpc": "2.0", "id": client.sequence, "auth": client.auth, "method": method, "params": params}
	if params == nil {
		delete(request, "params")
	}
	data, err := json.Marshal(request)
	if err != nil {
		test.Fatal(err)
	}
	_ = client.connection.SetDeadline(time.Now().Add(10 * time.Second))
	if _, err := client.connection.Write(append(data, '\n')); err != nil {
		test.Fatal(err)
	}
	line, err := client.reader.ReadBytes('\n')
	if err != nil {
		test.Fatal(err)
	}
	var response wireResponse
	if err := json.Unmarshal(line, &response); err != nil {
		test.Fatal(err)
	}
	if response.JSONRPC != "2.0" || string(response.ID) != fmt.Sprint(client.sequence) {
		test.Fatalf("bad envelope: %s", line)
	}
	return response
}

func success(test *testing.T, response wireResponse) map[string]any {
	test.Helper()
	if response.Error != nil {
		test.Fatalf("RPC error: %+v", response.Error)
	}
	var result map[string]any
	if err := json.Unmarshal(response.Result, &result); err != nil {
		test.Fatal(err)
	}
	return result
}

func expectError(test *testing.T, response wireResponse, code int) {
	test.Helper()
	if response.Error == nil || response.Error.Code != code {
		test.Fatalf("expected error %d, got %+v", code, response)
	}
}

func TestAuthentication(test *testing.T) {
	server := startTestServer(test, nil)
	client := connect(test, server, "")
	expectError(test, client.call(test, "system.capabilities", nil), -32001)
	client.auth = "wrong"
	expectError(test, client.call(test, "clipboard.set", map[string]any{"text": "unauthorized"}), -32001)
	success(test, client.call(test, "ping", nil))
	client.auth = "test-token"
	success(test, client.call(test, "system.capabilities", nil))
	if text := success(test, client.call(test, "clipboard.get", nil))["text"]; text != "" {
		test.Fatalf("unauthorized mutation: %v", text)
	}
	client.auth = "wrong"
	expectError(test, client.call(test, "terminal.list", nil), -32001)
}

func TestCertificateHashAndOpenAuthentication(test *testing.T) {
	hash := strings.Repeat("a1", 32)
	for _, token := range []string{"", "also-valid"} {
		test.Run("token="+token, func(test *testing.T) {
			server := startTestServer(test, func(config *Config) {
				config.AuthToken = token
				config.AllowedCertHashes = []string{strings.Repeat("b2", 32), hash}
			})
			client := connect(test, server, "")
			expectError(test, client.call(test, "terminal.list", nil), -32001)
			client.auth = hash
			success(test, client.call(test, "terminal.list", nil))
			if token != "" {
				client.auth = token
				success(test, client.call(test, "terminal.list", nil))
			}
		})
	}
	server := startTestServer(test, func(config *Config) { config.AuthToken = "" })
	success(test, connect(test, server, "").call(test, "system.capabilities", nil))
	if server, err := NewServer(Config{AllowedCertHashes: []string{"invalid"}}); err == nil {
		server.Close()
		test.Fatal("accepted malformed certificate hash")
	}
}

type testDisplays struct{}

func (testDisplays) Displays(context.Context) ([]Display, error) {
	return []Display{{ID: "injected", Width: 2560, Height: 1440, RefreshRate: 144}}, nil
}

func TestCapabilitiesAndPower(test *testing.T) {
	var mu sync.Mutex
	var actions []string
	server := startTestServer(test, func(config *Config) {
		config.DisplayProvider = testDisplays{}
		config.PowerExecutor = PowerExecutorFunc(func(_ context.Context, action string) error {
			mu.Lock()
			defer mu.Unlock()
			actions = append(actions, action)
			return nil
		})
	})
	client := connect(test, server, "test-token")
	result := success(test, client.call(test, "system.capabilities", nil))
	for key, expected := range map[string]string{"protocol": Protocol, "os": runtime.GOOS, "arch": runtime.GOARCH, "agentVersion": "0.8.0"} {
		if result[key] != expected {
			test.Errorf("%s: %v", key, result[key])
		}
	}
	if result["hostname"] == "" {
		test.Fatal("missing hostname")
	}
	if !reflect.DeepEqual(result["features"], []any{"terminal", "files", "clipboard", "power", "displays", "wallpaper"}) {
		test.Fatalf("unexpected features: %v", result["features"])
	}
	displays := result["displays"].([]any)
	if len(displays) != 1 || displays[0].(map[string]any)["id"] != "injected" {
		test.Fatal(displays)
	}
	for _, action := range []string{"lock", "sleep", "restart", "shutdown"} {
		result = success(test, client.call(test, "system.power", map[string]any{"action": action, "dryRun": true}))
		if result["accepted"] != true || result["action"] != action {
			test.Fatal(result)
		}
	}
	mu.Lock()
	count := len(actions)
	mu.Unlock()
	if count != 0 {
		test.Fatal("dryRun invoked power executor")
	}
	success(test, client.call(test, "system.power", map[string]any{"action": "lock"}))
	mu.Lock()
	valid := reflect.DeepEqual(actions, []string{"lock"})
	mu.Unlock()
	if !valid {
		test.Fatal("custom executor not invoked")
	}
	expectError(test, client.call(test, "system.power", map[string]any{"action": "explode", "dryRun": true}), -32602)
	if err := (DefaultPowerExecutor{}).Execute(context.Background(), "invalid"); err == nil {
		test.Fatal("default executor accepted invalid action")
	}
	fallback, err := (DefaultDisplayProvider{}).Displays(context.Background())
	if err != nil || len(fallback) != 1 || !fallback[0].Primary || !fallback[0].Estimated {
		test.Fatal(fallback, err)
	}
}

func TestClipboard(test *testing.T) {
	server := startTestServer(test, nil)
	client := connect(test, server, "test-token")
	for _, text := range []string{"你好 Aurora 🌌\nline two", "", "$(literal command); 'quoted'\r\n"} {
		result := success(test, client.call(test, "clipboard.set", map[string]any{"text": text}))
		if result["ok"] != true {
			test.Fatal(result)
		}
		if result := success(test, client.call(test, "clipboard.get", nil)); result["text"] != text {
			test.Fatal(result)
		}
	}
	expectError(test, client.call(test, "clipboard.set", nil), -32602)
	expectError(test, client.call(test, "clipboard.set", map[string]any{"text": strings.Repeat("x", MaxChunkBytes+1)}), -32602)
}

func TestTerminalReconnectAndClose(test *testing.T) {
	server := startTestServer(test, nil)
	client := connect(test, server, "test-token")
	created := success(test, client.call(test, "terminal.create", map[string]any{"name": "main", "cols": 100, "rows": 32}))
	identifier := created["sessionId"].(string)
	if created["name"] != "main" || created["cols"] != float64(100) || created["alive"] != true || created["pty"] != false {
		test.Fatal(created)
	}
	expectError(test, client.call(test, "terminal.create", map[string]any{"name": "main"}), -32000)
	command := "echo AURORA_TERM_OK\n"
	if runtime.GOOS == "windows" {
		command = "echo AURORA_TERM_OK\r\n"
	}
	result := success(test, client.call(test, "terminal.write", map[string]any{"sessionId": identifier, "data": command}))
	if result["written"] != float64(len(command)) {
		test.Fatal(result)
	}
	var output strings.Builder
	var offset int64
	deadline := time.Now().Add(8 * time.Second)
	for time.Now().Before(deadline) {
		result = success(test, client.call(test, "terminal.read", map[string]any{"sessionId": identifier, "offset": offset, "maxBytes": 32}))
		output.WriteString(result["data"].(string))
		next := int64(result["nextOffset"].(float64))
		if next < offset {
			test.Fatal("offset went backwards")
		}
		offset = next
		if strings.Contains(output.String(), "AURORA_TERM_OK") {
			break
		}
		time.Sleep(25 * time.Millisecond)
	}
	if !strings.Contains(output.String(), "AURORA_TERM_OK") {
		test.Fatalf("missing shell output: %q", output.String())
	}
	client.connection.Close()
	client = connect(test, server, "test-token")
	result = success(test, client.call(test, "terminal.read", map[string]any{"sessionId": identifier, "offset": 0}))
	if !strings.Contains(result["data"].(string), "AURORA_TERM_OK") || result["truncated"] != false {
		test.Fatal(result)
	}
	result = success(test, client.call(test, "terminal.read", map[string]any{"sessionId": identifier, "offset": offset}))
	if result["nextOffset"].(float64) < float64(offset) {
		test.Fatal(result)
	}
	success(test, client.call(test, "terminal.resize", map[string]any{"sessionId": identifier, "cols": 120, "rows": 40}))
	listed := success(test, client.call(test, "terminal.list", nil))["sessions"].([]any)
	if len(listed) != 1 || listed[0].(map[string]any)["cols"] != float64(120) {
		test.Fatal(listed)
	}
	result = success(test, client.call(test, "terminal.close", map[string]any{"sessionId": identifier}))
	if result["closed"] != true {
		test.Fatal(result)
	}
	if listed := success(test, client.call(test, "terminal.list", nil))["sessions"].([]any); len(listed) != 0 {
		test.Fatal(listed)
	}
	expectError(test, client.call(test, "terminal.read", map[string]any{"sessionId": identifier}), -32000)
}

func TestTerminalScrollback(test *testing.T) {
	session := &terminalSession{info: TerminalInfo{Alive: true}}
	data := bytes.Repeat([]byte("x"), ScrollbackBytes+123)
	_, _ = session.Write(data)
	_, _ = session.Write([]byte("END"))
	result, err := session.read(0, 10)
	if err != nil {
		test.Fatal(err)
	}
	read := result.(map[string]any)
	if read["startOffset"] != int64(126) || read["nextOffset"] != int64(136) || read["truncated"] != true {
		test.Fatal(read)
	}
	session.info.Alive = false
	result, err = session.read(int64(len(data)), 10)
	if err != nil {
		test.Fatal(err)
	}
	read = result.(map[string]any)
	if read["data"] != "END" || read["eof"] != true {
		test.Fatal(read)
	}
	if _, err := session.read(-1, 10); err == nil {
		test.Fatal("accepted negative offset")
	}
	if _, err := session.read(int64(len(data)+4), 10); err == nil {
		test.Fatal("accepted future offset")
	}
}

func TestFilesRoundTripAndTraversal(test *testing.T) {
	server := startTestServer(test, nil)
	client := connect(test, server, "test-token")
	data := []byte("Aurora file transfer\x00\xff\n你好")
	upload := map[string]any{"path": "notes.txt", "offset": 0, "dataBase64": base64.StdEncoding.EncodeToString(data), "truncate": true}
	result := success(test, client.call(test, "fs.upload", upload))
	if result["written"] != float64(len(data)) || result["totalSize"] != float64(len(data)) {
		test.Fatal(result)
	}
	entries := success(test, client.call(test, "fs.list", map[string]any{"path": "."}))["entries"].([]any)
	if len(entries) != 1 || entries[0].(map[string]any)["path"] != "notes.txt" {
		test.Fatal(entries)
	}
	var combined []byte
	for offset := 0; offset < len(data); {
		result = success(test, client.call(test, "fs.download", map[string]any{"path": "notes.txt", "offset": offset, "maxBytes": 7}))
		chunk, err := base64.StdEncoding.DecodeString(result["dataBase64"].(string))
		if err != nil {
			test.Fatal(err)
		}
		digest := sha256.Sum256(chunk)
		if result["sha256"] != hex.EncodeToString(digest[:]) || result["sha256Scope"] != "chunk" {
			test.Fatal(result)
		}
		combined = append(combined, chunk...)
		offset += len(chunk)
		if result["eof"] != (offset == len(data)) {
			test.Fatal(result)
		}
	}
	if !bytes.Equal(combined, data) {
		test.Fatal("download mismatch")
	}
	result = success(test, client.call(test, "fs.download", map[string]any{"path": "notes.txt"}))
	digest := sha256.Sum256(data)
	if result["sha256"] != hex.EncodeToString(digest[:]) || result["eof"] != true {
		test.Fatal(result)
	}
	result = success(test, client.call(test, "fs.download", map[string]any{"path": "notes.txt", "offset": len(data)}))
	if result["size"] != float64(0) || result["eof"] != true {
		test.Fatal(result)
	}
	for _, path := range []string{"../outside.txt", "a/../../outside.txt", "..\\outside.txt", filepath.Join(filepath.Dir(server.rootPath), "outside.txt"), "notes.txt:secret", "trailing. "} {
		for _, method := range []string{"fs.list", "fs.download", "fs.upload"} {
			test.Run(method+"/"+path, func(test *testing.T) {
				expectError(test, client.call(test, method, map[string]any{"path": path, "dataBase64": "eA=="}), -32602)
			})
		}
	}
	expectError(test, client.call(test, "fs.upload", map[string]any{"path": "bad", "dataBase64": "!invalid"}), -32602)
	expectError(test, client.call(test, "fs.download", map[string]any{"path": "notes.txt", "offset": -1}), -32602)
	expectError(test, client.call(test, "fs.download", map[string]any{"path": "notes.txt", "maxBytes": MaxChunkBytes + 1}), -32602)
	expectError(test, client.call(test, "fs.upload", map[string]any{"path": "notes.txt", "offset": 1, "truncate": true, "dataBase64": "eA=="}), -32602)
	success(test, client.call(test, "fs.upload", map[string]any{"path": "notes.txt", "offset": len(data), "dataBase64": "IQ=="}))
	success(test, client.call(test, "fs.upload", map[string]any{"path": "notes.txt", "truncate": true, "dataBase64": ""}))
	if result := success(test, client.call(test, "fs.download", map[string]any{"path": "notes.txt"})); result["totalSize"] != float64(0) {
		test.Fatal(result)
	}
}

func TestSymlinkEscape(test *testing.T) {
	server := startTestServer(test, nil)
	outside := test.TempDir()
	if err := os.WriteFile(filepath.Join(outside, "secret.txt"), []byte("secret"), 0600); err != nil {
		test.Fatal(err)
	}
	link := filepath.Join(server.rootPath, "escape")
	if err := os.Symlink(outside, link); err != nil {
		if runtime.GOOS != "windows" {
			test.Fatal(err)
		}
		command := exec.Command("cmd.exe", "/D", "/C", "mklink", "/J", link, outside)
		if output, err := command.CombinedOutput(); err != nil {
			test.Fatalf("create test junction: %v: %s", err, output)
		}
	}
	client := connect(test, server, "test-token")
	for _, method := range []string{"fs.list", "fs.download", "fs.upload"} {
		path := "escape/secret.txt"
		if method == "fs.list" {
			path = "escape"
		}
		expectError(test, client.call(test, method, map[string]any{"path": path, "dataBase64": "eA==", "truncate": true}), -32602)
	}
	expectError(test, client.call(test, "fs.upload", map[string]any{"path": "escape/new.txt", "dataBase64": "eA=="}), -32602)
	if contents, err := os.ReadFile(filepath.Join(outside, "secret.txt")); err != nil || string(contents) != "secret" {
		test.Fatal("outside file modified", err)
	}
}

func TestProtocolFramingAndNotifications(test *testing.T) {
	server := startTestServer(test, nil)
	client := connect(test, server, "test-token")
	_ = client.connection.SetDeadline(time.Now().Add(5 * time.Second))
	for _, item := range []struct {
		line string
		code int
	}{
		{"{bad}\n", -32700},
		{"[]\n", -32600},
		{"{\"jsonrpc\":\"1.0\",\"id\":1,\"method\":\"ping\"}\n", -32600},
		{"{\"jsonrpc\":\"2.0\",\"id\":true,\"method\":\"ping\"}\n", -32600},
	} {
		if _, err := io.WriteString(client.connection, item.line); err != nil {
			test.Fatal(err)
		}
		line, err := client.reader.ReadBytes('\n')
		if err != nil {
			test.Fatal(err)
		}
		var response wireResponse
		if err := json.Unmarshal(line, &response); err != nil {
			test.Fatal(err)
		}
		expectError(test, response, item.code)
	}
	notification := `{"jsonrpc":"2.0","auth":"test-token","method":"clipboard.set","params":{"text":"notification"}}` + "\n"
	if _, err := io.WriteString(client.connection, notification); err != nil {
		test.Fatal(err)
	}
	if result := success(test, client.call(test, "clipboard.get", nil)); result["text"] != "notification" {
		test.Fatal(result)
	}
	expectError(test, client.call(test, "unknown", nil), -32601)
	expectError(test, client.call(test, "system.capabilities", []any{}), -32602)
	if _, err := io.WriteString(client.connection, `{"jsonrpc":"2.0","id":"string-id","method":"ping"}`+"\r\n"); err != nil {
		test.Fatal(err)
	}
	line, err := client.reader.ReadBytes('\n')
	if err != nil || !bytes.Contains(line, []byte(`"id":"string-id"`)) {
		test.Fatal(string(line), err)
	}
	partial := `{"jsonrpc":"2.0","id":99,"method":"ping"}`
	if _, err := io.WriteString(client.connection, partial[:15]); err != nil {
		test.Fatal(err)
	}
	if _, err := io.WriteString(client.connection, partial[15:]+"\n"); err != nil {
		test.Fatal(err)
	}
	if _, err := client.reader.ReadBytes('\n'); err != nil {
		test.Fatal(err)
	}
}

func TestOversizedRequestAndConcurrentConnections(test *testing.T) {
	server := startTestServer(test, nil)
	client := connect(test, server, "test-token")
	_ = client.connection.SetDeadline(time.Now().Add(5 * time.Second))
	_, _ = client.connection.Write(bytes.Repeat([]byte("x"), MaxLineBytes+100))
	if _, err := client.reader.ReadByte(); err == nil {
		test.Fatal("oversized request was accepted")
	}
	var wait sync.WaitGroup
	for index := 0; index < 12; index++ {
		wait.Add(1)
		go func() {
			defer wait.Done()
			client := connect(test, server, "test-token")
			success(test, client.call(test, "system.capabilities", nil))
		}()
	}
	wait.Wait()
}

func TestShutdownStopsTerminalsAndIdleConnections(test *testing.T) {
	server := startTestServer(test, nil)
	client := connect(test, server, "test-token")
	created := success(test, client.call(test, "terminal.create", nil))
	server.terminals.mu.Lock()
	session := server.terminals.sessions[created["sessionId"].(string)]
	server.terminals.mu.Unlock()
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	if err := server.Shutdown(ctx); err != nil {
		test.Fatal(err)
	}
	select {
	case <-session.done:
	default:
		test.Fatal("terminal remains running")
	}
	if session.snapshot().Alive {
		test.Fatal("terminal remains alive")
	}
	_ = client.connection.SetReadDeadline(time.Now().Add(time.Second))
	if _, err := client.reader.ReadByte(); err == nil {
		test.Fatal("idle connection remains open")
	}
	if err := server.Close(); err != nil {
		test.Fatal(err)
	}
	if err := server.Start(); err != ErrServerClosed {
		test.Fatalf("restart after close: %v", err)
	}
}

func TestTerminalLimitsAndExit(test *testing.T) {
	server := startTestServer(test, func(config *Config) { config.MaxTerminalSessions = 1 })
	client := connect(test, server, "test-token")
	expectError(test, client.call(test, "terminal.create", map[string]any{"cols": -1}), -32602)
	created := success(test, client.call(test, "terminal.create", map[string]any{"shell": testShell()}))
	identifier := created["sessionId"]
	expectError(test, client.call(test, "terminal.create", nil), -32000)
	success(test, client.call(test, "terminal.write", map[string]any{"sessionId": identifier, "data": "exit\r\n"}))
	deadline := time.Now().Add(5 * time.Second)
	for {
		result := success(test, client.call(test, "terminal.read", map[string]any{"sessionId": identifier}))
		if result["eof"] == true {
			break
		}
		if time.Now().After(deadline) {
			test.Fatal("terminal did not exit")
		}
		time.Sleep(20 * time.Millisecond)
	}
	success(test, client.call(test, "terminal.close", map[string]any{"sessionId": identifier}))
}

func testShell() string {
	if runtime.GOOS == "windows" {
		return "cmd.exe"
	}
	return "/bin/sh"
}

func TestSunshineStateCertAndLoopbackAuth(test *testing.T) {
	fakeCertDer := []byte("aurora-paired-client-x509-der-bytes-fixture")
	certPem := string(pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: fakeCertDer}))
	expectedDigest := sha256.Sum256(fakeCertDer)
	expectedHex := hex.EncodeToString(expectedDigest[:])

	statePath := filepath.Join(test.TempDir(), "sunshine_state.json")
	stateJSON, _ := json.Marshal(map[string]any{
		"root": map[string]any{
			"named_devices": []any{
				map[string]any{"name": "Aurora-Mobile", "certificate": certPem},
			},
		},
	})
	if err := os.WriteFile(statePath, stateJSON, 0600); err != nil {
		test.Fatal(err)
	}

	server := startTestServer(test, func(config *Config) {
		config.AuthToken = ""
		config.SunshineStateFile = statePath
		config.TrustLoopback = false
	})

	unauth := connect(test, server, "")
	expectError(test, unauth.call(test, "system.capabilities", nil), -32001)

	paired := connect(test, server, strings.ToUpper(expectedHex))
	caps := success(test, paired.call(test, "system.capabilities", nil))
	if caps["protocol"] != Protocol {
		test.Fatalf("unexpected protocol %v", caps["protocol"])
	}

	loopbackTrusted := startTestServer(test, func(config *Config) {
		config.AuthToken = "secret-lan-token"
		config.TrustLoopback = true
	})
	localClient := connect(test, loopbackTrusted, "")
	localCaps := success(test, localClient.call(test, "system.capabilities", nil))
	if localCaps["protocol"] != Protocol {
		test.Fatalf("loopback trust failed: %v", localCaps["protocol"])
	}
}
