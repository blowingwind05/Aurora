//go:build linux || darwin

// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"errors"
	"os"

	"golang.org/x/sys/unix"
)

func validateStateDirectory(_ int, info *unix.Stat_t) error {
	if info.Uid != uint32(os.Geteuid()) || info.Mode&0077 != 0 {
		return errors.New("state directory must be owned by the current user and private (0700)")
	}
	return nil
}

func validateStateFile(info *unix.Stat_t) error {
	if info.Mode&unix.S_IFMT != unix.S_IFREG || info.Uid != uint32(os.Geteuid()) ||
		info.Mode&0077 != 0 || info.Nlink != 1 {
		return errors.New("embedded node state must be a private regular file")
	}
	return nil
}
