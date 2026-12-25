//go:build !android

// SPDX-License-Identifier: GPL-3.0-only

package main

func updateAndroidNetworkState(_ []mobileNetInterface, _, _ string, _ uint64) bool { return false }
func takeUDPBinding() string                                                       { return "" }
