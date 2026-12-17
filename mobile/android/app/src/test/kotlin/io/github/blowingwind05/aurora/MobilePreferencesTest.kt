// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.model.*
import org.junit.Assert.*
import org.junit.Test

class MobilePreferencesTest {
    @Test fun perDeviceAudioAndBitrate() {
        val first = HostStreamProfile(hostKey = "one")
        assertEquals(80, first.streamVolumePercent)
        val muted = first.copy(streamVolumePercent = 37, playAudioOnPhone = false, bitrateKbps = 500)
        val resumed = muted.copy(playAudioOnPhone = true)
        assertEquals(37, resumed.streamVolumePercent)
        assertEquals(500, resumed.bitrateKbps)
        assertFalse(resumed.muteHostSpeakers)
        assertEquals(80, HostStreamProfile(hostKey = "two").streamVolumePercent)
    }

    @Test fun navigationAndLegacySettings() {
        assertEquals(BottomTab.More, BottomTab.activeFor(MobileView.Settings))
        assertEquals(BottomTab.Devices, BottomTab.activeFor(MobileView.PortForward))
        assertEquals(BottomTab.Account, BottomTab.activeFor(MobileView.Accounts))
        assertEquals(TouchInputMode.DirectTouch, TouchInputMode.fromLabel("触屏直连"))
        assertEquals(TouchInputMode.Touchpad, TouchInputMode.fromLabel("触控指针"))
        assertEquals(8, WallpaperChoice.BuiltInPresets.distinctBy { it.id }.size)
        assertFalse(WallpaperChoice.Default in WallpaperChoice.BuiltInPresets)
    }
}
