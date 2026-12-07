package agent

import (
	"fmt"
	"os"
	"os/exec"
	"sync"
	"syscall"
	"unsafe"
)

var (
	kernel32                 = syscall.NewLazyDLL("kernel32.dll")
	createJobObject          = kernel32.NewProc("CreateJobObjectW")
	setInformationJobObject  = kernel32.NewProc("SetInformationJobObject")
	assignProcessToJobObject = kernel32.NewProc("AssignProcessToJobObject")
	terminateJobObject       = kernel32.NewProc("TerminateJobObject")
)

type jobBasicLimits struct {
	PerProcessUserTimeLimit int64
	PerJobUserTimeLimit     int64
	LimitFlags              uint32
	MinimumWorkingSetSize   uintptr
	MaximumWorkingSetSize   uintptr
	ActiveProcessLimit      uint32
	Affinity                uintptr
	PriorityClass           uint32
	SchedulingClass         uint32
}

type jobExtendedLimits struct {
	BasicLimitInformation jobBasicLimits
	IOCounters            [6]uint64
	ProcessMemoryLimit    uintptr
	JobMemoryLimit        uintptr
	PeakProcessMemoryUsed uintptr
	PeakJobMemoryUsed     uintptr
}

type processTree struct {
	mu  sync.Mutex
	job syscall.Handle
}

func prepareProcess(command *exec.Cmd) {
	command.SysProcAttr = &syscall.SysProcAttr{HideWindow: true, CreationFlags: 0x08000000}
}

func attachProcess(command *exec.Cmd) (*processTree, error) {
	handle, _, callErr := createJobObject.Call(0, 0)
	if handle == 0 {
		return nil, fmt.Errorf("create terminal job: %w", callErr)
	}
	job := syscall.Handle(handle)
	limits := jobExtendedLimits{}
	limits.BasicLimitInformation.LimitFlags = 0x00002000
	result, _, callErr := setInformationJobObject.Call(handle, 9, uintptr(unsafe.Pointer(&limits)), unsafe.Sizeof(limits))
	if result == 0 {
		syscall.CloseHandle(job)
		return nil, fmt.Errorf("configure terminal job: %w", callErr)
	}
	process, err := syscall.OpenProcess(0x0101, false, uint32(command.Process.Pid))
	if err != nil {
		syscall.CloseHandle(job)
		return nil, err
	}
	defer syscall.CloseHandle(process)
	result, _, callErr = assignProcessToJobObject.Call(handle, uintptr(process))
	if result == 0 {
		syscall.CloseHandle(job)
		return nil, fmt.Errorf("assign terminal job: %w", callErr)
	}
	return &processTree{job: job}, nil
}

func (tree *processTree) kill() {
	tree.mu.Lock()
	defer tree.mu.Unlock()
	if tree.job != 0 {
		terminateJobObject.Call(uintptr(tree.job), 1)
	}
}

func (tree *processTree) close() {
	tree.mu.Lock()
	defer tree.mu.Unlock()
	if tree.job != 0 {
		syscall.CloseHandle(tree.job)
		tree.job = 0
	}
}

func isFileAlias(info os.FileInfo) bool {
	attrs, ok := info.Sys().(*syscall.Win32FileAttributeData)
	return !ok || attrs.FileAttributes&syscall.FILE_ATTRIBUTE_REPARSE_POINT != 0
}
