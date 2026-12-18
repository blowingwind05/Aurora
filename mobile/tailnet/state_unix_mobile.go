//go:build unix

// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"errors"
	"os"

	"golang.org/x/sys/unix"
)

func validateStateDirectory(fd int, info *unix.Stat_t) error {
	// Tighten only the already opened directory, never a symlink target.
	if info.Uid == uint32(os.Geteuid()) && unix.Fchmod(fd, 0700) == nil {
		if err := unix.Fstat(fd, info); err != nil {
			return err
		}
	}
	// Some Android app sandboxes retain group bits.
	if info.Uid != uint32(os.Geteuid()) || info.Mode&0007 != 0 {
		return errors.New("state directory must be owned by the app user without world permissions")
	}
	return nil
}

func validateStateFile(info *unix.Stat_t) error {
	if info.Mode&unix.S_IFMT != unix.S_IFREG || info.Uid != uint32(os.Geteuid()) || info.Mode&0007 != 0 {
		return errors.New("mobile embedded node state must be a private regular file")
	}
	return nil
}
