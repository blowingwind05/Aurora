package agent

import (
	"context"
	"errors"
	"runtime"
	"syscall"
	"unicode/utf16"
	"unicode/utf8"
	"unsafe"
)

var (
	user32          = syscall.NewLazyDLL("user32.dll")
	openClipboard   = user32.NewProc("OpenClipboard")
	closeClipboard  = user32.NewProc("CloseClipboard")
	registerFormat  = user32.NewProc("RegisterClipboardFormatW")
	formatAvailable = user32.NewProc("IsClipboardFormatAvailable")
	getData         = user32.NewProc("GetClipboardData")
	setData         = user32.NewProc("SetClipboardData")
	emptyClipboard  = user32.NewProc("EmptyClipboard")
	createWindow    = user32.NewProc("CreateWindowExW")
	destroyWindow   = user32.NewProc("DestroyWindow")
	globalAlloc     = kernel32.NewProc("GlobalAlloc")
	globalLock      = kernel32.NewProc("GlobalLock")
	globalUnlock    = kernel32.NewProc("GlobalUnlock")
	globalFree      = kernel32.NewProc("GlobalFree")
	globalSize      = kernel32.NewProc("GlobalSize")
)

const unicodeText = 13

func sensitiveClipboard(available func(string) bool) bool {
	for _, name := range []string{"ExcludeClipboardContentFromMonitorProcessing", "CanIncludeInClipboardHistory", "Clipboard Viewer Ignore"} {
		if available(name) {
			return true
		}
	}
	return false
}

func markedFormat(name string) bool {
	wide, _ := syscall.UTF16PtrFromString(name)
	id, _, _ := registerFormat.Call(uintptr(unsafe.Pointer(wide)))
	if id == 0 {
		return true
	}
	present, _, _ := formatAvailable.Call(id)
	return present != 0
}

func (OSClipboard) Get(ctx context.Context) (string, error) {
	if err := ctx.Err(); err != nil {
		return "", err
	}
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	if ok, _, err := openClipboard.Call(0); ok == 0 {
		return "", err
	}
	defer closeClipboard.Call()
	if sensitiveClipboard(markedFormat) {
		return "", nil
	}
	if ok, _, _ := formatAvailable.Call(unicodeText); ok == 0 {
		return "", nil
	}
	handle, _, err := getData.Call(unicodeText)
	if handle == 0 {
		return "", err
	}
	size, _, _ := globalSize.Call(handle)
	if size < 2 {
		return "", errors.New("invalid clipboard size")
	}
	address, _, err := globalLock.Call(handle)
	if address == 0 {
		return "", err
	}
	defer globalUnlock.Call(handle)
	units := unsafe.Slice((*uint16)(unsafe.Pointer(address)), min(size/2, MaxChunkBytes+1))
	for i, unit := range units {
		if unit == 0 {
			text := string(utf16.Decode(units[:i]))
			if len(text) > MaxChunkBytes {
				break
			}
			return text, nil
		}
	}
	return "", errors.New("unterminated or oversized clipboard text")
}

func (OSClipboard) Set(ctx context.Context, text string) error {
	if err := ctx.Err(); err != nil {
		return err
	}
	if len(text) > MaxChunkBytes || !utf8.ValidString(text) {
		return errors.New("invalid clipboard text")
	}
	units, err := syscall.UTF16FromString(text)
	if err != nil {
		return err
	}
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	// EmptyClipboard requires an owner for the subsequent SetClipboardData.
	class, _ := syscall.UTF16PtrFromString("STATIC")
	window, _, err := createWindow.Call(0, uintptr(unsafe.Pointer(class)), 0, 0, 0, 0, 0, 0, ^uintptr(2), 0, 0, 0)
	if window == 0 {
		return err
	}
	defer destroyWindow.Call(window)
	if ok, _, err := openClipboard.Call(window); ok == 0 {
		return err
	}
	defer closeClipboard.Call()
	handle, _, err := globalAlloc.Call(2, uintptr(len(units)*2))
	if handle == 0 {
		return err
	}
	defer func() {
		if handle != 0 {
			globalFree.Call(handle)
		}
	}()
	address, _, err := globalLock.Call(handle)
	if address == 0 {
		return err
	}
	copy(unsafe.Slice((*uint16)(unsafe.Pointer(address)), len(units)), units)
	globalUnlock.Call(handle)
	if ok, _, err := emptyClipboard.Call(); ok == 0 {
		return err
	}
	if ok, _, err := setData.Call(unicodeText, handle); ok == 0 {
		return err
	}
	handle = 0 // Ownership transferred to Windows.
	return nil
}
