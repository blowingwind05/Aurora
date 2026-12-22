// SPDX-License-Identifier: GPL-3.0-only
package main

import (
	"bytes"
	"context"
	"net"
	"testing"
	"time"
)

func TestPresenceWarmupRetry(t *testing.T) {
	client, server := net.Pipe()
	defer client.Close()
	defer server.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 650*time.Millisecond)
	defer cancel()
	request := make([]byte, presenceSize)
	copy(request, presenceMagic)
	request[presenceKind] = 1
	request[presenceKind+1] = 79
	go func() {
		buf := make([]byte, presenceSize)
		for i := 0; i < 2; i++ {
			if _, err := server.Read(buf); err != nil || !bytes.Equal(buf, request) {
				return
			}
		}
		buf[presenceKind] = 2
		buf[presenceKind+1]++
		_, _ = server.Write(buf)
		buf[presenceKind+1]--
		_, _ = server.Write(buf)
	}()
	response, err := exchangePresence(ctx, client, request)
	if err != nil || response[presenceKind+1] != 79 {
		t.Fatalf("retry: %v", err)
	}
}

func TestLateMobilePresence(t *testing.T) {
	client, server := net.Pipe()
	defer client.Close()
	defer server.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 2100*time.Millisecond)
	defer cancel()
	request := make([]byte, presenceSize)
	copy(request, presenceMagic)
	request[presenceKind] = 1
	go func() {
		buf := make([]byte, presenceSize)
		for range 3 {
			if _, err := server.Read(buf); err != nil || !bytes.Equal(buf, request) {
				return
			}
		}
		buf[presenceKind] = 2
		_, _ = server.Write(buf)
	}()
	if _, err := exchangePresence(ctx, client, request); err != nil {
		t.Fatal(err)
	}
}

func TestPresencePhoneOnlyOnce(t *testing.T) {
	client, server := net.Pipe()
	defer client.Close()
	defer server.Close()
	ctx, cancel := context.WithTimeout(t.Context(), 450*time.Millisecond)
	defer cancel()
	request := make([]byte, presenceSize)
	copy(request, presenceMagic)
	request[presenceKind] = 1
	done := make(chan error, 1)
	go func() {
		_, err := exchangePresenceWithRetry(ctx, client, request, false)
		done <- err
		client.Close()
	}()
	buf := make([]byte, presenceSize)
	if _, err := server.Read(buf); err != nil || !bytes.Equal(buf, request) {
		t.Fatal("missing startup probe")
	}
	if n, _ := server.Read(buf); n != 0 {
		t.Fatal("unexpected phone retry")
	}
	if err := <-done; err != errNoPresenceReply {
		t.Fatalf("unexpected error: %v", err)
	}
}
