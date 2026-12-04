package agent

import (
	"bytes"
	"context"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/json"
	"errors"
	"io"
	"strings"
	"unicode/utf8"
)

const (
	Protocol      = "AURORA/AGENT/1"
	Version       = "0.8.0"
	MaxLineBytes  = 4 << 20
	MaxChunkBytes = 256 << 10
)

type Request struct {
	JSONRPC string          `json:"jsonrpc"`
	ID      json.RawMessage `json:"id,omitempty"`
	Auth    string          `json:"auth,omitempty"`
	Method  string          `json:"method"`
	Params  json.RawMessage `json:"params,omitempty"`
}

type RPCError struct {
	Code    int    `json:"code"`
	Message string `json:"message"`
}

func (err *RPCError) Error() string { return err.Message }

type Response struct {
	JSONRPC string          `json:"jsonrpc"`
	ID      json.RawMessage `json:"id"`
	Result  any             `json:"result,omitempty"`
	Error   *RPCError       `json:"error"`
}

func invalidParams(message string) *RPCError { return &RPCError{-32602, message} }

func decodeParams(raw json.RawMessage, target any) error {
	if len(raw) == 0 {
		raw = json.RawMessage(`{}`)
	}
	if trimmed := bytes.TrimSpace(raw); len(trimmed) == 0 || trimmed[0] != '{' {
		return invalidParams("params must be an object")
	}
	if err := json.Unmarshal(raw, target); err != nil {
		return invalidParams("invalid params")
	}
	return nil
}

func splitLines(data []byte, atEOF bool) (int, []byte, error) {
	if index := bytes.IndexByte(data, '\n'); index >= 0 {
		if index > MaxLineBytes {
			return 0, nil, errors.New("request too large")
		}
		return index + 1, bytes.TrimSuffix(data[:index], []byte{'\r'}), nil
	}
	if len(data) > MaxLineBytes {
		return 0, nil, errors.New("request too large")
	}
	if atEOF && len(data) > 0 {
		return 0, nil, io.ErrUnexpectedEOF
	}
	return 0, nil, nil
}

func (server *Server) authorized(auth string, fromLoopback bool) bool {
	if server.config.TrustLoopback && fromLoopback {
		return true
	}
	dynamicCerts := server.pairedSunshineCertDigests()
	if len(server.credentials) == 0 && server.config.SunshineStateFile == "" {
		return true
	}
	if auth == "" {
		return false
	}
	matched := 0
	for _, candidate := range []string{auth, strings.ToLower(auth)} {
		digest := sha256.Sum256([]byte(candidate))
		for _, expected := range server.credentials {
			matched |= subtle.ConstantTimeCompare(digest[:], expected[:])
		}
		for _, expected := range dynamicCerts {
			matched |= subtle.ConstantTimeCompare(digest[:], expected[:])
		}
	}
	return matched == 1
}

func (server *Server) handle(ctx context.Context, line []byte) *Response {
	return server.handleFrom(ctx, line, false)
}

func (server *Server) handleFrom(ctx context.Context, line []byte, fromLoopback bool) *Response {
	response := &Response{JSONRPC: "2.0", ID: json.RawMessage("null")}
	if !utf8.Valid(line) || !json.Valid(line) {
		response.Error = &RPCError{-32700, "parse error"}
		return response
	}
	var request Request
	if err := json.Unmarshal(line, &request); err != nil || request.JSONRPC != "2.0" || request.Method == "" {
		response.Error = &RPCError{-32600, "invalid request"}
		return response
	}
	if len(request.ID) > 0 {
		var identifier any
		decoder := json.NewDecoder(bytes.NewReader(request.ID))
		decoder.UseNumber()
		if err := decoder.Decode(&identifier); err != nil {
			response.Error = &RPCError{-32600, "invalid request"}
			return response
		}
		switch identifier.(type) {
		case nil, string, json.Number:
			response.ID = request.ID
		default:
			response.Error = &RPCError{-32600, "invalid request"}
			return response
		}
	}
	if request.Method != "ping" && !server.authorized(request.Auth, fromLoopback) {
		response.Error = &RPCError{-32001, "unauthorized"}
	} else {
		result, err := server.dispatch(ctx, request.Method, request.Params)
		if err != nil {
			var rpcError *RPCError
			if errors.As(err, &rpcError) {
				response.Error = rpcError
			} else {
				response.Error = &RPCError{-32000, err.Error()}
			}
		} else {
			response.Result = result
		}
	}
	if len(request.ID) == 0 {
		return nil
	}
	return response
}

func (server *Server) dispatch(ctx context.Context, method string, params json.RawMessage) (any, error) {
	switch method {
	case "ping":
		return map[string]any{"protocol": Protocol}, nil
	case "system.capabilities":
		return server.capabilities(ctx, params)
	case "system.power":
		return server.power(ctx, params)
	case "clipboard.get", "clipboard.set":
		return server.clipboard(ctx, method, params)
	case "terminal.create", "terminal.list", "terminal.write", "terminal.read", "terminal.resize", "terminal.close":
		return server.terminals.call(ctx, method, params)
	case "fs.list", "fs.upload", "fs.download":
		return server.files(ctx, method, params)
	default:
		return nil, &RPCError{-32601, "method not found"}
	}
}
