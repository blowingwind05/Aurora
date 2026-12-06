//go:build android

// SPDX-License-Identifier: GPL-3.0-only

package main

import (
	"net"
	"net/netip"
	"strings"
	"sync"
	"time"

	"tailscale.com/net/netmon"
)

var androidNetState struct {
	mu         sync.RWMutex
	interfaces []netmon.Interface
}

func init() {
	// Android API 30+ SELinux blocks untrusted_app from binding NETLINK_ROUTE,
	// so Go's stdlib net.Interfaces() fails with EACCES and prevents tsnet's
	// netmon.New() from starting. Register an Android-safe interface getter
	// backed by ConnectivityManager snapshots pushed from Kotlin, with an
	// SELinux-safe UDP route-probe + loopback fallback.
	netmon.RegisterInterfaceGetter(androidNetInterfaces)
}

func updateAndroidNetworkState(ifaces []mobileNetInterface, defaultIfName, defaultGateway string) {
	converted := make([]netmon.Interface, 0, len(ifaces))
	nextIndex := 1
	for _, raw := range ifaces {
		name := strings.TrimSpace(raw.Name)
		if name == "" {
			continue
		}
		var addrs []net.Addr
		for _, cidr := range raw.Addresses {
			cidr = strings.TrimSpace(cidr)
			if cidr == "" {
				continue
			}
			if pfx, err := netip.ParsePrefix(cidr); err == nil {
				ip := pfx.Addr().Unmap()
				bits := pfx.Bits()
				total := 32
				if ip.Is6() {
					total = 128
				}
				addrs = append(addrs, &net.IPNet{
					IP:   ip.AsSlice(),
					Mask: net.CIDRMask(bits, total),
				})
				continue
			}
			if ip, err := netip.ParseAddr(cidr); err == nil {
				ip = ip.Unmap()
				total := 32
				if ip.Is6() {
					total = 128
				}
				addrs = append(addrs, &net.IPNet{
					IP:   ip.AsSlice(),
					Mask: net.CIDRMask(total, total),
				})
			}
		}
		if len(addrs) == 0 {
			continue
		}
		mtu := raw.MTU
		if mtu <= 0 {
			mtu = 1500
		}
		flags := net.Flags(0)
		if raw.Up {
			flags |= net.FlagUp | net.FlagRunning
		}
		if raw.Loopback {
			flags |= net.FlagLoopback
		} else {
			flags |= net.FlagMulticast
		}
		idx := raw.Index
		if idx <= 0 {
			idx = nextIndex
		}
		nextIndex++
		converted = append(converted, netmon.Interface{
			Interface: &net.Interface{
				Index: idx,
				MTU:   mtu,
				Name:  name,
				Flags: flags,
			},
			AltAddrs: addrs,
		})
	}

	defaultIfName = strings.TrimSpace(defaultIfName)
	defaultGateway = strings.TrimSpace(defaultGateway)

	androidNetState.mu.Lock()
	androidNetState.interfaces = converted
	netmon.UpdateLastKnownDefaultRouteInterface(defaultIfName)
	netmon.UpdateLastKnownDefaultGateway(defaultGateway)
	androidNetState.mu.Unlock()
}

func androidNetInterfaces() ([]netmon.Interface, error) {
	androidNetState.mu.RLock()
	cached := androidNetState.interfaces
	androidNetState.mu.RUnlock()

	if len(cached) > 0 {
		out := make([]netmon.Interface, len(cached))
		copy(out, cached)
		return out, nil
	}

	// Fallback before Kotlin pushes ConnectivityManager state (or if empty):
	// ask the kernel to select outbound source IPs via unconnected-I/O UDP dial,
	// which is permitted under Android SELinux.
	var addrs []net.Addr
	if ip, ok := androidOutboundIP("udp4", "8.8.8.8:53"); ok {
		addrs = append(addrs, &net.IPNet{IP: ip.AsSlice(), Mask: net.CIDRMask(32, 32)})
	}
	if ip, ok := androidOutboundIP("udp6", "[2001:4860:4860::8888]:53"); ok {
		addrs = append(addrs, &net.IPNet{IP: ip.AsSlice(), Mask: net.CIDRMask(128, 128)})
	}

	out := make([]netmon.Interface, 0, 2)
	if len(addrs) > 0 {
		out = append(out, netmon.Interface{
			Interface: &net.Interface{
				Index: 2,
				MTU:   1500,
				Name:  "android",
				Flags: net.FlagUp | net.FlagRunning | net.FlagMulticast,
			},
			AltAddrs: addrs,
		})
	}
	// Always include loopback so netmon.New() never fails even when offline.
	out = append(out, netmon.Interface{
		Interface: &net.Interface{
			Index: 1,
			MTU:   65536,
			Name:  "lo",
			Flags: net.FlagUp | net.FlagLoopback | net.FlagRunning,
		},
		AltAddrs: []net.Addr{
			&net.IPNet{IP: net.IPv4(127, 0, 0, 1), Mask: net.CIDRMask(8, 32)},
			&net.IPNet{IP: net.IPv6loopback, Mask: net.CIDRMask(128, 128)},
		},
	})
	return out, nil
}

func androidOutboundIP(network, addr string) (netip.Addr, bool) {
	d := net.Dialer{Timeout: 2 * time.Second}
	c, err := d.Dial(network, addr)
	if err != nil {
		return netip.Addr{}, false
	}
	defer c.Close()
	ua, ok := c.LocalAddr().(*net.UDPAddr)
	if !ok {
		return netip.Addr{}, false
	}
	ip, ok := netip.AddrFromSlice(ua.IP)
	if !ok {
		return netip.Addr{}, false
	}
	ip = ip.Unmap()
	if ip.IsLoopback() || ip.IsUnspecified() {
		return netip.Addr{}, false
	}
	return ip, true
}
