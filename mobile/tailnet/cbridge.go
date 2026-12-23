//go:build cgo

// SPDX-License-Identifier: GPL-3.0-only

package main

/*
#include <stdlib.h>
*/
import "C"
import (
	"encoding/json"
	"os"
	"path/filepath"
	"runtime/debug"
	"time"
	"unsafe"
)

//export AuroraTailnetInit
func AuroraTailnetInit(rootDir *C.char, deviceModel *C.char) *C.char {
	started := time.Now()
	globalManagerMu.Lock()
	defer globalManagerMu.Unlock()

	root := C.GoString(rootDir)
	if root != "" {
		_ = os.MkdirAll(root, 0700)
		if f, err := os.OpenFile(filepath.Join(root, "go-crash.log"), os.O_CREATE|os.O_WRONLY|os.O_TRUNC, 0600); err == nil {
			_ = debug.SetCrashOutput(f, debug.CrashOptions{})
			_ = f.Close()
		}
	}

	if globalManager != nil {
		globalManager.Close()
		globalManager = nil
	}
	mgr, err := newMobileTailnetManager(root, C.GoString(deviceModel), started)
	if err != nil {
		payload, _ := json.Marshal(map[string]any{"ok": false, "error": err.Error()})
		return C.CString(string(payload))
	}
	globalManager = mgr
	return C.CString(`{"ok":true}`)
}

//export AuroraTailnetCall
func AuroraTailnetCall(requestJSON *C.char) *C.char {
	globalManagerMu.RLock()
	defer globalManagerMu.RUnlock()

	if globalManager == nil {
		return C.CString(`{"id":null,"ok":false,"result":null,"error":"AuroraTailnet not initialized"}`)
	}
	reply := globalManager.CallJSON(C.GoString(requestJSON))
	return C.CString(reply)
}

//export AuroraTailnetShutdown
func AuroraTailnetShutdown() {
	globalManagerMu.Lock()
	defer globalManagerMu.Unlock()

	if globalManager != nil {
		globalManager.Close()
		globalManager = nil
	}
}

//export AuroraTailnetFreeString
func AuroraTailnetFreeString(ptr *C.char) {
	if ptr != nil {
		C.free(unsafe.Pointer(ptr))
	}
}
