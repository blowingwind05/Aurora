package agent

import (
	"context"
	"encoding/json"
	"errors"
	"os"
	"os/exec"
	"runtime"
)

type Display struct {
	ID          string  `json:"id"`
	Name        string  `json:"name"`
	Width       int     `json:"width"`
	Height      int     `json:"height"`
	RefreshRate float64 `json:"refreshRate"`
	Virtual     bool    `json:"virtual"`
	Primary     bool    `json:"primary,omitempty"`
	Estimated   bool    `json:"estimated,omitempty"`
}

type DisplayProvider interface {
	Displays(context.Context) ([]Display, error)
}

type DefaultDisplayProvider struct{}

func (DefaultDisplayProvider) Displays(context.Context) ([]Display, error) {
	return []Display{{ID: "1", Name: "Primary Display", Width: 1920, Height: 1080, RefreshRate: 60, Primary: true, Estimated: true}}, nil
}

type PowerExecutor interface {
	Execute(context.Context, string) error
}

type PowerExecutorFunc func(context.Context, string) error

func (executor PowerExecutorFunc) Execute(ctx context.Context, action string) error {
	return executor(ctx, action)
}

type DefaultPowerExecutor struct{}

func validPowerAction(action string) bool {
	switch action {
	case "lock", "sleep", "restart", "shutdown":
		return true
	}
	return false
}

func (DefaultPowerExecutor) Execute(ctx context.Context, action string) error {
	if !validPowerAction(action) {
		return invalidParams("invalid power action")
	}
	var command string
	var args []string
	switch runtime.GOOS {
	case "windows":
		switch action {
		case "lock":
			command, args = "rundll32.exe", []string{"user32.dll,LockWorkStation"}
		case "sleep":
			command, args = "rundll32.exe", []string{"powrprof.dll,SetSuspendState", "0,1,0"}
		case "restart":
			command, args = "shutdown.exe", []string{"/r", "/t", "5"}
		case "shutdown":
			command, args = "shutdown.exe", []string{"/s", "/t", "5"}
		}
	case "darwin":
		switch action {
		case "lock":
			command, args = "/System/Library/CoreServices/Menu Extras/User.menu/Contents/Resources/CGSession", []string{"-suspend"}
		case "sleep":
			command, args = "/usr/bin/pmset", []string{"sleepnow"}
		case "restart":
			command, args = "/sbin/shutdown", []string{"-r", "now"}
		case "shutdown":
			command, args = "/sbin/shutdown", []string{"-h", "now"}
		}
	case "linux":
		switch action {
		case "lock":
			command, args = "loginctl", []string{"lock-session"}
		case "sleep":
			command, args = "systemctl", []string{"suspend"}
		case "restart":
			command, args = "systemctl", []string{"reboot"}
		case "shutdown":
			command, args = "systemctl", []string{"poweroff"}
		}
	default:
		return errors.New("power control unsupported on this OS")
	}
	return exec.CommandContext(ctx, command, args...).Run()
}

func (server *Server) capabilities(ctx context.Context, params json.RawMessage) (any, error) {
	if err := decodeParams(params, &struct{}{}); err != nil {
		return nil, err
	}
	hostname, err := os.Hostname()
	if err != nil {
		return nil, err
	}
	displays, err := server.config.DisplayProvider.Displays(ctx)
	if err != nil {
		return nil, err
	}
	if len(displays) == 0 {
		displays, _ = (DefaultDisplayProvider{}).Displays(ctx)
	}
	return map[string]any{"protocol": Protocol, "hostname": hostname, "os": runtime.GOOS, "arch": runtime.GOARCH, "agentVersion": Version, "features": []string{"terminal", "files", "clipboard", "power", "displays", "wallpaper"}, "displays": displays}, nil
}

func (server *Server) power(ctx context.Context, params json.RawMessage) (any, error) {
	var request struct {
		Action string `json:"action"`
		DryRun bool   `json:"dryRun"`
	}
	if err := decodeParams(params, &request); err != nil {
		return nil, err
	}
	if !validPowerAction(request.Action) {
		return nil, invalidParams("invalid power action")
	}
	if !request.DryRun {
		if err := server.config.PowerExecutor.Execute(ctx, request.Action); err != nil {
			return nil, err
		}
	}
	return map[string]any{"accepted": true, "action": request.Action}, nil
}
