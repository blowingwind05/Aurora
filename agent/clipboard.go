package agent

import (
	"context"
	"encoding/json"
	"errors"
	"os/exec"
	"runtime"
	"strings"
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

type boundedOutput struct{ data []byte }

func (output *boundedOutput) Write(data []byte) (int, error) {
	if len(output.data)+len(data) > MaxChunkBytes {
		return 0, errors.New("clipboard exceeds size limit")
	}
	output.data = append(output.data, data...)
	return len(data), nil
}

func (OSClipboard) Get(ctx context.Context) (string, error) {
	var command *exec.Cmd
	switch runtime.GOOS {
	case "windows":
		command = exec.CommandContext(ctx, "powershell.exe", "-NoProfile", "-NonInteractive", "-Command", "$ErrorActionPreference='Stop'; [Console]::OutputEncoding=New-Object System.Text.UTF8Encoding($false); $text=Get-Clipboard -Raw; if ($null -ne $text) { [Console]::Write($text) }")
	case "darwin":
		command = exec.CommandContext(ctx, "/usr/bin/pbpaste")
	default:
		return "", errors.New("OS clipboard unsupported")
	}
	var output boundedOutput
	command.Stdout = &output
	if err := command.Run(); err != nil {
		return "", err
	}
	return string(output.data), nil
}

func (OSClipboard) Set(ctx context.Context, text string) error {
	var command *exec.Cmd
	switch runtime.GOOS {
	case "windows":
		command = exec.CommandContext(ctx, "powershell.exe", "-NoProfile", "-NonInteractive", "-Command", "$ErrorActionPreference='Stop'; [Console]::InputEncoding=New-Object System.Text.UTF8Encoding($false); $text=[Console]::In.ReadToEnd(); Set-Clipboard -Value $text")
	case "darwin":
		command = exec.CommandContext(ctx, "/usr/bin/pbcopy")
	default:
		return errors.New("OS clipboard unsupported")
	}
	command.Stdin = strings.NewReader(text)
	return command.Run()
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
