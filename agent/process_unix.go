//go:build !windows

package agent

import (
	"os"
	"os/exec"
	"sync"
	"syscall"
)

type processTree struct {
	mu  sync.Mutex
	pid int
}

func prepareProcess(command *exec.Cmd) { command.SysProcAttr = &syscall.SysProcAttr{Setpgid: true} }

func attachProcess(command *exec.Cmd) (*processTree, error) {
	return &processTree{pid: command.Process.Pid}, nil
}

func (tree *processTree) kill() {
	tree.mu.Lock()
	defer tree.mu.Unlock()
	if tree.pid != 0 {
		_ = syscall.Kill(-tree.pid, syscall.SIGKILL)
	}
}

func (tree *processTree) close() {
	tree.mu.Lock()
	defer tree.mu.Unlock()
	if tree.pid != 0 {
		_ = syscall.Kill(-tree.pid, syscall.SIGKILL)
		tree.pid = 0
	}
}

func isFileAlias(info os.FileInfo) bool {
	return info.Mode()&os.ModeSymlink != 0
}
