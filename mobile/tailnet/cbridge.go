//go:build cgo

// SPDX-License-Identifier: GPL-3.0-only

package main

/*
#include <stdlib.h>
*/
import "C"
import (
	"encoding/json"
	"unsafe"
)

//export AuroraTailnetInit
func AuroraTailnetInit(rootDir *C.char, deviceModel *C.char) *C.char {
	globalManagerMu.Lock()
	defer globalManagerMu.Unlock()

	if globalManager != nil {
		globalManager.Close()
		globalManager = nil
	}
	mgr, err := NewMobileTailnetManager(C.GoString(rootDir), C.GoString(deviceModel))
	if err != nil {
		payload, _ := json.Marshal(map[string]any{"ok": false, "error": err.Error()})
		return C.CString(string(payload))
	}
	globalManager = mgr
	return C.CString(`{"ok":true}`)
}

//export AuroraTailnetCall
func AuroraTailnetCall(requestJSON *C.char) *C.char {
	globalManagerMu.Lock()
	mgr := globalManager
	globalManagerMu.Unlock()

	if mgr == nil {
		return C.CString(`{"id":null,"ok":false,"result":null,"error":"AuroraTailnet not initialized"}`)
	}
	reply := mgr.CallJSON(C.GoString(requestJSON))
	return C.CString(reply)
}

//export AuroraTailnetShutdown
func AuroraTailnetShutdown() {
	globalManagerMu.Lock()
	mgr := globalManager
	globalManager = nil
	globalManagerMu.Unlock()

	if mgr != nil {
		mgr.Close()
	}
}

//export AuroraTailnetFreeString
func AuroraTailnetFreeString(ptr *C.char) {
	if ptr != nil {
		C.free(unsafe.Pointer(ptr))
	}
}
