package agent

import (
	"bufio"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"encoding/pem"
	"errors"
	"net"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

var ErrServerClosed = errors.New("agent server closed")

type Config struct {
	ListenAddr          string
	AuthToken           string
	AllowedCertHashes   []string
	SunshineStateFile   string
	TrustLoopback       bool
	ShareRootDir        string
	DisplayProvider     DisplayProvider
	PowerExecutor       PowerExecutor
	ClipboardProvider   ClipboardProvider
	MaxConnections      int
	MaxTerminalSessions int
	RequestTimeout      time.Duration
	IdleTimeout         time.Duration
}

type Server struct {
	config      Config
	credentials [][sha256.Size]byte
	root        *os.Root
	rootPath    string
	fileMu      sync.Mutex
	clipboardMu sync.Mutex
	terminals   *terminalManager
	ctx         context.Context
	cancel      context.CancelFunc
	mu          sync.Mutex
	listener    net.Listener
	connections map[net.Conn]struct{}
	closed      bool
	wg          sync.WaitGroup
	done        chan struct{}
}

func NewServer(config Config) (*Server, error) {
	if config.ListenAddr == "" {
		config.ListenAddr = "127.0.0.1:43827"
	}
	if config.MaxConnections == 0 {
		config.MaxConnections = 128
	}
	if config.MaxTerminalSessions == 0 {
		config.MaxTerminalSessions = 32
	}
	if config.RequestTimeout == 0 {
		config.RequestTimeout = 15 * time.Second
	}
	if config.IdleTimeout == 0 {
		config.IdleTimeout = 5 * time.Minute
	}
	if config.MaxConnections < 1 || config.MaxTerminalSessions < 1 || config.RequestTimeout < 0 || config.IdleTimeout < 0 {
		return nil, errors.New("invalid server limits")
	}
	var credentials [][sha256.Size]byte
	if config.AuthToken != "" {
		credentials = append(credentials, sha256.Sum256([]byte(config.AuthToken)))
	}
	for _, hash := range config.AllowedCertHashes {
		decoded, err := hex.DecodeString(hash)
		if err != nil || len(decoded) != sha256.Size {
			return nil, errors.New("certificate hashes must be 64 hexadecimal characters")
		}
		credentials = append(credentials, sha256.Sum256([]byte(hash)))
	}
	if config.ShareRootDir == "" {
		home, err := os.UserHomeDir()
		if err != nil {
			return nil, err
		}
		config.ShareRootDir = filepath.Join(home, "Downloads", "AuroraShare")
	}
	path, err := filepath.Abs(config.ShareRootDir)
	if err != nil {
		return nil, err
	}
	if err = os.MkdirAll(path, 0700); err != nil {
		return nil, err
	}
	path, err = filepath.EvalSymlinks(path)
	if err != nil {
		return nil, err
	}
	root, err := os.OpenRoot(path)
	if err != nil {
		return nil, err
	}
	if config.DisplayProvider == nil {
		config.DisplayProvider = DefaultDisplayProvider{}
	}
	if config.PowerExecutor == nil {
		config.PowerExecutor = DefaultPowerExecutor{}
	}
	if config.ClipboardProvider == nil {
		config.ClipboardProvider = NewDefaultClipboardProvider()
	}
	ctx, cancel := context.WithCancel(context.Background())
	server := &Server{config: config, credentials: credentials, root: root, rootPath: path, ctx: ctx, cancel: cancel, connections: make(map[net.Conn]struct{}), done: make(chan struct{})}
	server.terminals = newTerminalManager(config.MaxTerminalSessions)
	return server, nil
}

func (server *Server) attach(listener net.Listener) error {
	server.mu.Lock()
	defer server.mu.Unlock()
	if server.closed {
		return ErrServerClosed
	}
	if server.listener != nil {
		return errors.New("server already started")
	}
	server.listener = listener
	server.wg.Add(1)
	return nil
}

func (server *Server) Start() error {
	listener, err := net.Listen("tcp", server.config.ListenAddr)
	if err != nil {
		return err
	}
	if err = server.attach(listener); err != nil {
		listener.Close()
		return err
	}
	go func() { _ = server.serve(listener) }()
	return nil
}

func (server *Server) ListenAndServe() error {
	listener, err := net.Listen("tcp", server.config.ListenAddr)
	if err != nil {
		return err
	}
	if err = server.attach(listener); err != nil {
		listener.Close()
		return err
	}
	return server.serve(listener)
}

func (server *Server) Serve(listener net.Listener) error {
	if err := server.attach(listener); err != nil {
		return err
	}
	return server.serve(listener)
}

func (server *Server) Addr() net.Addr {
	server.mu.Lock()
	defer server.mu.Unlock()
	if server.listener == nil {
		return nil
	}
	return server.listener.Addr()
}

func (server *Server) serve(listener net.Listener) error {
	defer server.wg.Done()
	defer server.beginShutdown()
	for {
		connection, err := listener.Accept()
		if err != nil {
			server.mu.Lock()
			closed := server.closed
			server.mu.Unlock()
			if closed {
				return nil
			}
			return err
		}
		server.mu.Lock()
		if server.closed || len(server.connections) >= server.config.MaxConnections {
			server.mu.Unlock()
			connection.Close()
			continue
		}
		server.connections[connection] = struct{}{}
		server.wg.Add(1)
		server.mu.Unlock()
		go server.handleConnection(connection)
	}
}

func (server *Server) handleConnection(connection net.Conn) {
	defer server.wg.Done()
	defer func() {
		connection.Close()
		server.mu.Lock()
		delete(server.connections, connection)
		server.mu.Unlock()
	}()
	scanner := bufio.NewScanner(connection)
	scanner.Buffer(make([]byte, 4096), MaxLineBytes+2)
	scanner.Split(splitLines)
	encoder := json.NewEncoder(connection)
	fromLoopback := isLoopbackConn(connection)
	for {
		_ = connection.SetReadDeadline(time.Now().Add(server.config.IdleTimeout))
		if !scanner.Scan() {
			return
		}
		ctx, cancel := context.WithTimeout(server.ctx, server.config.RequestTimeout)
		response := server.handleFrom(ctx, scanner.Bytes(), fromLoopback)
		cancel()
		if response == nil {
			continue
		}
		_ = connection.SetWriteDeadline(time.Now().Add(server.config.RequestTimeout))
		if err := encoder.Encode(response); err != nil {
			return
		}
	}
}

func isLoopbackConn(conn net.Conn) bool {
	tcp, ok := conn.RemoteAddr().(*net.TCPAddr)
	return ok && tcp.IP != nil && tcp.IP.IsLoopback()
}

func (server *Server) pairedSunshineCertDigests() [][sha256.Size]byte {
	if server.config.SunshineStateFile == "" {
		return nil
	}
	raw, err := os.ReadFile(server.config.SunshineStateFile)
	if err != nil || len(raw) == 0 {
		return nil
	}
	var doc any
	if err := json.Unmarshal(raw, &doc); err != nil {
		return nil
	}
	var digests [][sha256.Size]byte
	var walk func(any)
	walk = func(v any) {
		switch node := v.(type) {
		case map[string]any:
			for k, child := range node {
				if strings.EqualFold(k, "certificate") || strings.EqualFold(k, "cert") {
					if pemStr, ok := child.(string); ok {
						rest := []byte(pemStr)
						for len(rest) > 0 {
							var block *pem.Block
							block, rest = pem.Decode(rest)
							if block == nil {
								break
							}
							if block.Type == "CERTIFICATE" && len(block.Bytes) > 0 {
								certShaHex := hex.EncodeToString(sha256Sum(block.Bytes))
								digests = append(digests, sha256.Sum256([]byte(certShaHex)))
							}
						}
					}
				} else {
					walk(child)
				}
			}
		case []any:
			for _, item := range node {
				walk(item)
			}
		}
	}
	walk(doc)
	return digests
}

func sha256Sum(b []byte) []byte {
	s := sha256.Sum256(b)
	return s[:]
}

func (server *Server) beginShutdown() {
	server.mu.Lock()
	if server.closed {
		server.mu.Unlock()
		return
	}
	server.closed = true
	server.cancel()
	if server.listener != nil {
		server.listener.Close()
	}
	for connection := range server.connections {
		connection.Close()
	}
	server.mu.Unlock()
	go func() {
		server.terminals.closeAll()
		server.wg.Wait()
		server.root.Close()
		close(server.done)
	}()
}

func (server *Server) Shutdown(ctx context.Context) error {
	server.beginShutdown()
	select {
	case <-server.done:
		return nil
	case <-ctx.Done():
		return ctx.Err()
	}
}

func (server *Server) Close() error { return server.Shutdown(context.Background()) }
