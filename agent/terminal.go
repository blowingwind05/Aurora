package agent

import (
	"context"
	"crypto/rand"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"os/exec"
	"path/filepath"
	"runtime"
	"sort"
	"strings"
	"sync"
	"time"
)

const ScrollbackBytes = 512 << 10

type TerminalInfo struct {
	SessionID string `json:"sessionId"`
	Name      string `json:"name"`
	Shell     string `json:"shell"`
	Cols      int    `json:"cols"`
	Rows      int    `json:"rows"`
	CreatedAt int64  `json:"createdAt"`
	Alive     bool   `json:"alive"`
	PTY       bool   `json:"pty"`
}

type terminalSession struct {
	mu       sync.Mutex
	writeMu  sync.Mutex
	info     TerminalInfo
	buffer   []byte
	start    int64
	command  *exec.Cmd
	stdin    io.WriteCloser
	tree     *processTree
	done     chan struct{}
	stopOnce sync.Once
}

func (session *terminalSession) Write(data []byte) (int, error) {
	session.mu.Lock()
	defer session.mu.Unlock()
	written := len(data)
	if len(data) >= ScrollbackBytes {
		session.start += int64(len(session.buffer) + len(data) - ScrollbackBytes)
		session.buffer = append(session.buffer[:0], data[len(data)-ScrollbackBytes:]...)
	} else {
		if excess := len(session.buffer) + len(data) - ScrollbackBytes; excess > 0 {
			copy(session.buffer, session.buffer[excess:])
			session.buffer = session.buffer[:len(session.buffer)-excess]
			session.start += int64(excess)
		}
		session.buffer = append(session.buffer, data...)
	}
	return written, nil
}

func (session *terminalSession) snapshot() TerminalInfo {
	session.mu.Lock()
	defer session.mu.Unlock()
	return session.info
}

func (session *terminalSession) stop() {
	session.stopOnce.Do(func() {
		session.tree.kill()
		_ = session.command.Process.Kill()
		_ = session.stdin.Close()
	})
	<-session.done
}

func (session *terminalSession) write(ctx context.Context, data string) (int, error) {
	result := make(chan struct {
		written int
		err     error
	}, 1)
	go func() {
		session.writeMu.Lock()
		defer session.writeMu.Unlock()
		if err := ctx.Err(); err != nil {
			result <- struct {
				written int
				err     error
			}{0, err}
			return
		}
		written, err := io.WriteString(session.stdin, data)
		result <- struct {
			written int
			err     error
		}{written, err}
	}()
	select {
	case outcome := <-result:
		return outcome.written, outcome.err
	case <-ctx.Done():
		session.stop()
		return 0, ctx.Err()
	}
}

func (session *terminalSession) read(offset int64, maxBytes int) (any, error) {
	session.mu.Lock()
	defer session.mu.Unlock()
	end := session.start + int64(len(session.buffer))
	if offset < 0 || offset > end {
		return nil, invalidParams("offset outside terminal output")
	}
	truncated := offset < session.start
	if truncated {
		offset = session.start
	}
	count := min(int64(maxBytes), end-offset)
	data := session.buffer[offset-session.start : offset-session.start+count]
	return map[string]any{"data": string(data), "dataBase64": base64.StdEncoding.EncodeToString(data), "nextOffset": offset + count, "eof": !session.info.Alive && offset+count == end, "startOffset": session.start, "truncated": truncated}, nil
}

type terminalManager struct {
	mu       sync.Mutex
	sessions map[string]*terminalSession
	limit    int
	closed   bool
}

func newTerminalManager(limit int) *terminalManager {
	return &terminalManager{sessions: make(map[string]*terminalSession), limit: limit}
}

func shellCommand(shell string) (string, []string, error) {
	switch shell {
	case "pwsh", "pwsh.exe", "powershell", "powershell.exe", "cmd", "cmd.exe", "zsh", "bash", "sh":
	case "":
		var candidates []string
		if runtime.GOOS == "windows" {
			candidates = []string{"pwsh.exe", "cmd.exe"}
		} else {
			candidates = []string{"/bin/zsh", "/bin/sh"}
		}
		for _, candidate := range candidates {
			if path, err := exec.LookPath(candidate); err == nil {
				shell = path
				break
			}
		}
	default:
		return "", nil, invalidParams("unsupported shell")
	}
	if shell == "" {
		return "", nil, errors.New("no shell available")
	}
	path, err := exec.LookPath(shell)
	if err != nil {
		return "", nil, err
	}
	var args []string
	switch strings.ToLower(filepath.Base(path)) {
	case "cmd", "cmd.exe":
		args = []string{"/D", "/Q"}
	case "pwsh", "pwsh.exe", "powershell", "powershell.exe":
		args = []string{"-NoLogo", "-NoProfile", "-NoExit", "-Command", "-"}
	default:
		args = []string{"-i"}
	}
	return path, args, nil
}

func (manager *terminalManager) create(ctx context.Context, name, shell string, cols, rows int) (any, error) {
	manager.mu.Lock()
	defer manager.mu.Unlock()
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	if manager.closed {
		return nil, ErrServerClosed
	}
	if len(manager.sessions) >= manager.limit {
		return nil, errors.New("terminal session limit reached")
	}
	if len(name) > 256 {
		return nil, invalidParams("terminal name too long")
	}
	for _, session := range manager.sessions {
		if name != "" && session.snapshot().Name == name {
			return nil, errors.New("terminal name already exists")
		}
	}
	path, args, err := shellCommand(shell)
	if err != nil {
		return nil, err
	}
	var random [16]byte
	if _, err = rand.Read(random[:]); err != nil {
		return nil, err
	}
	identifier := "term-" + hex.EncodeToString(random[:])
	if name == "" {
		name = identifier
	}
	command := exec.Command(path, args...)
	command.WaitDelay = 500 * time.Millisecond
	prepareProcess(command)
	stdin, err := command.StdinPipe()
	if err != nil {
		return nil, err
	}
	session := &terminalSession{info: TerminalInfo{SessionID: identifier, Name: name, Shell: path, Cols: cols, Rows: rows, CreatedAt: time.Now().Unix(), Alive: true}, command: command, stdin: stdin, done: make(chan struct{}), buffer: make([]byte, 0, ScrollbackBytes)}
	command.Stdout, command.Stderr = session, session
	if err = command.Start(); err != nil {
		stdin.Close()
		return nil, err
	}
	session.tree, err = attachProcess(command)
	if err != nil {
		_ = command.Process.Kill()
		_ = stdin.Close()
		_ = command.Wait()
		return nil, err
	}
	manager.sessions[identifier] = session
	go func() {
		_ = command.Wait()
		session.tree.close()
		_ = stdin.Close()
		session.mu.Lock()
		session.info.Alive = false
		session.mu.Unlock()
		close(session.done)
	}()
	return session.snapshot(), nil
}

func (manager *terminalManager) call(ctx context.Context, method string, params json.RawMessage) (any, error) {
	var request struct {
		SessionID string `json:"sessionId"`
		Name      string `json:"name"`
		Shell     string `json:"shell"`
		Cols      int    `json:"cols"`
		Rows      int    `json:"rows"`
		Data      string `json:"data"`
		Offset    int64  `json:"offset"`
		MaxBytes  int    `json:"maxBytes"`
	}
	if err := decodeParams(params, &request); err != nil {
		return nil, err
	}
	if method == "terminal.create" || method == "terminal.resize" {
		if method == "terminal.create" {
			if request.Cols == 0 {
				request.Cols = 100
			}
			if request.Rows == 0 {
				request.Rows = 32
			}
		}
		if request.Cols < 1 || request.Cols > 1000 || request.Rows < 1 || request.Rows > 1000 {
			return nil, invalidParams("terminal dimensions must be between 1 and 1000")
		}
	}
	if method == "terminal.create" {
		return manager.create(ctx, request.Name, request.Shell, request.Cols, request.Rows)
	}
	manager.mu.Lock()
	if method == "terminal.list" {
		sessions := make([]TerminalInfo, 0, len(manager.sessions))
		for _, session := range manager.sessions {
			sessions = append(sessions, session.snapshot())
		}
		manager.mu.Unlock()
		sort.Slice(sessions, func(first, second int) bool { return sessions[first].SessionID < sessions[second].SessionID })
		return map[string]any{"sessions": sessions}, nil
	}
	session := manager.sessions[request.SessionID]
	manager.mu.Unlock()
	if session == nil {
		return nil, errors.New("terminal session not found")
	}
	switch method {
	case "terminal.write":
		if len(request.Data) > MaxChunkBytes {
			return nil, invalidParams("terminal write exceeds 256 KiB")
		}
		written, err := session.write(ctx, request.Data)
		if err != nil {
			return nil, err
		}
		return map[string]any{"written": written}, nil
	case "terminal.read":
		if request.MaxBytes == 0 {
			request.MaxBytes = 16384
		}
		if request.MaxBytes < 1 || request.MaxBytes > MaxChunkBytes {
			return nil, invalidParams("maxBytes must be between 1 and 262144")
		}
		return session.read(request.Offset, request.MaxBytes)
	case "terminal.resize":
		session.mu.Lock()
		session.info.Cols, session.info.Rows = request.Cols, request.Rows
		session.mu.Unlock()
		return map[string]any{"ok": true, "pty": false}, nil
	case "terminal.close":
		session.stop()
		manager.mu.Lock()
		delete(manager.sessions, request.SessionID)
		manager.mu.Unlock()
		return map[string]any{"closed": true}, nil
	}
	return nil, &RPCError{-32601, "method not found"}
}

func (manager *terminalManager) closeAll() {
	manager.mu.Lock()
	manager.closed = true
	sessions := manager.sessions
	manager.sessions = make(map[string]*terminalSession)
	manager.mu.Unlock()
	var wait sync.WaitGroup
	for _, session := range sessions {
		wait.Add(1)
		go func() { defer wait.Done(); session.stop() }()
	}
	wait.Wait()
}
