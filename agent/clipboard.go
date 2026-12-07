package agent

import (
	"context"
	"encoding/json"
	"errors"
	"runtime"
	"sync"
)

type ClipboardProvider interface {
	Get(context.Context) (string, error)
	Set(context.Context, string) error
}

type MemoryClipboard struct {
	mu   sync.RWMutex
	text string
}

func (clipboard *MemoryClipboard) Get(ctx context.Context) (string, error) {
	if err := ctx.Err(); err != nil {
		return "", err
	}
	clipboard.mu.RLock()
	defer clipboard.mu.RUnlock()
	return clipboard.text, nil
}

func (clipboard *MemoryClipboard) Set(ctx context.Context, text string) error {
	if err := ctx.Err(); err != nil {
		return err
	}
	clipboard.mu.Lock()
	defer clipboard.mu.Unlock()
	clipboard.text = text
	return nil
}

type OSClipboard struct{}

func NewDefaultClipboardProvider() ClipboardProvider {
	if runtime.GOOS == "windows" || runtime.GOOS == "darwin" {
		return OSClipboard{}
	}
	return &MemoryClipboard{}
}

func (server *Server) clipboard(ctx context.Context, method string, params json.RawMessage) (any, error) {
	var request struct {
		Text *string `json:"text"`
	}
	if err := decodeParams(params, &request); err != nil {
		return nil, err
	}
	server.clipboardMu.Lock()
	defer server.clipboardMu.Unlock()
	if method == "clipboard.get" {
		text, err := server.config.ClipboardProvider.Get(ctx)
		if err != nil {
			return nil, err
		}
		if len(text) > MaxChunkBytes {
			return nil, errors.New("clipboard exceeds size limit")
		}
		return map[string]any{"text": text}, nil
	}
	if request.Text == nil || len(*request.Text) > MaxChunkBytes {
		return nil, invalidParams("text is required and must not exceed 256 KiB")
	}
	if err := server.config.ClipboardProvider.Set(ctx, *request.Text); err != nil {
		return nil, err
	}
	return map[string]any{"ok": true}, nil
}
