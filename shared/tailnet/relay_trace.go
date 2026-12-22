// SPDX-License-Identifier: GPL-3.0-only
package main

import (
	"io"
	"net"
	"sync/atomic"
	"time"
)

// Enabled only by the local diagnostic client. No peer addresses or payloads.
type relayEvent struct {
	ID     uint64
	Port   int
	Event  string
	Millis int64
	Bytes  int
}
type relaySink func(relayEvent)

var relayObserver atomic.Pointer[relaySink]
var nextTraceID atomic.Uint64

func relayTrace(listener net.Listener) func(string, int) {
	sink := relayObserver.Load()
	if sink == nil {
		return nil
	}
	address, ok := listener.Addr().(*net.TCPAddr)
	if !ok || !address.IP.IsLoopback() {
		return nil
	}
	id := nextTraceID.Add(1)
	start := time.Now()
	return func(event string, n int) {
		(*sink)(relayEvent{id, address.Port, event, time.Since(start).Milliseconds(), n})
	}
}

type observedWriter struct {
	io.Writer
	count int
	label string
	trace func(string, int)
}

func (w *observedWriter) Write(p []byte) (int, error) {
	n, err := w.Writer.Write(p)
	if w.count < 8 || err != nil {
		label := w.label
		if err != nil {
			label += "_error"
		}
		w.trace(label, n)
		w.count++
	}
	return n, err
}
