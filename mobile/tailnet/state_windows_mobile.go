//go:build windows

// SPDX-License-Identifier: GPL-3.0-only

package main

import "os"

func prepareStateDir(dir string) (func(), error) {
	if err := os.MkdirAll(dir, 0700); err != nil {
		return nil, err
	}
	return func() {}, nil
}
