// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.protocol.DisplayInventory
import io.github.blowingwind05.aurora.ui.screens.StreamPage
import io.github.blowingwind05.aurora.ui.screens.ShortcutHost
import org.junit.Assert.*
import org.junit.Test

class MobilePreferencesTest {
    @Test fun screensaverUploadKeepsUhdPresetsAndLimitsImports() {
        val initial = AuroraUiState()
        assertEquals(WallpaperChoice.Screensavers.first(), initial.draftWallpaper)
        assertEquals(initial.draftWallpaper, initial.savedWallpaper)
        WallpaperChoice.Screensavers.forEach {
            assertEquals(3840, it.privacyMaxEdge)
            assertEquals(2560, it.copy(customUri = "content://photos/example").privacyMaxEdge)
        }
    }

    @Test fun controlCenterFiltersByHostAndKeepsPrivacyUnderSafety() {
        val session = ActiveStreamSession(AuroraDevice("pc", "PC", online = true), HostStreamProfile("pc"), "host", 48984)
        assertTrue(session.nativeTouchEnabled(true))
        assertFalse(session.nativeTouchEnabled(false))
        assertFalse(session.copy(watchOnly = true).nativeTouchEnabled(true))
        for (os in listOf("macOS", "mac", "darwin", "linux", "")) {
            assertFalse(session.copy(device = session.device.copy(platform = os)).nativeTouchEnabled(true))
        }
        val windows = ShortcutHost.Windows.defaults().associateBy { it.name }
        val other = ShortcutHost.Other.defaults().map { it.name }
        for ((name, chord) in mapOf("任务视图" to "Win+Tab", "显示桌面" to "Win+D", "安全选项" to "Ctrl+Alt+Del")) {
            assertEquals(chord, windows.getValue(name).chord)
            assertFalse(name in other)
        }
        assertEquals(StreamPage.Safety, StreamPage.Wallpaper.parent)
        assertEquals(listOf("host", "720p", "1080p", "1440p"), StreamPreferences.controlResolutions.map { it.wireKey })
    }

    @Test fun sharedStreamingTableAndLegacyProfiles() {
        assertEquals(listOf(30, 60, 120, 144), StreamPreferences.fpsOptions)
        assertEquals(60, StreamPreferences.defaultFps)
        assertEquals(60, StreamPreferences.restoreFps(90))
        assertEquals(144, StreamPreferences.restoreFps(144))
        assertEquals(500..150_000, StreamPreferences.bitrateRange)
        assertEquals(500, StreamPreferences.bitrateSteps.step)
        val profile = HostStreamProfile("pc", resolutionMode = HostResolutionMode.P1080, fps = 120)
        assertEquals(28_500, profile.bitrateKbps)
        assertEquals(17_125, profile.copy(bitrateOverrideKbps = 17_125).bitrateKbps)
        assertEquals(HostResolutionMode.P1080, HostResolutionMode.fromKey("1920x1080"))
        assertEquals(HostResolutionMode.P1080, HostResolutionMode.fromKey("1080p"))
        assertEquals(HostResolutionMode.FitScreen, HostResolutionMode.fromKey("screen"))
        assertEquals(HostResolutionMode.entries - HostResolutionMode.FitScreen, StreamPreferences.resolutions)
        assertNull(StreamPreferences["privacy-mode"].default)
        assertFalse(StreamPreferences["privacy-mode"].launch)
        assertTrue(StreamPreferences["video-codec"].launch)
        assertFalse(StreamPreferences["chroma"].launch)
        assertEquals(listOf("4:2:0", "4:4:4"), StreamPreferences.chromaOptions.map { it.chromaText() })
        assertEquals(listOf("auto"), StreamPreferences["video-codec"].choices)
        val first = AuroraUiState().profileFor(AuroraDevice("new", "New", online = true))
        assertEquals(HostResolutionMode.FollowHost, first.resolutionMode)
        assertEquals(60, first.fps)
        assertNull(first.bitrateOverrideKbps)
        assertEquals(10_000, first.bitrateKbps)
        assertFalse(first.yuv444Enabled)
        assertEquals(10_000, StreamPreferences.defaultBitrate(HostResolutionMode.FitScreen, 90))
        assertEquals(28_500, StreamPreferences.defaultBitrate(HostResolutionMode.P1080, 120))
    }

    @Test fun chromaFieldsAreTypedAndIndependentFromResolution() {
        fun parse(value: String, capability: String) = requireNotNull(DisplayInventory.parse("""
            {"status":"ok","activeDisplayId":7,"canConfigure":true,
             "videoWidth":1920,"videoHeight":1080,"videoFps":60,
             "videoChroma":$value,"canConfigureChroma":$capability,
             "displays":[{"id":7,"ready":true,"kind":"physical","width":1920,"height":1080}]}
        """))
        assertTrue(parse("444", "true").canConfigureChroma)
        assertEquals(444, parse("444", "true").videoChroma)
        assertFalse(parse("420", "\"true\"").canConfigureChroma)
        for (bad in listOf("null", "422", "\"444\"", "{}")) {
            val inventory = parse(bad, "true")
            assertNull(inventory.videoChroma)
            assertTrue(inventory.canResize)
        }
    }

    @Test fun unavailableCaptureDoesNotInvalidatePhysicalOutputs() {
        for (id in listOf("null", "0", "11", "4294967296", "99")) {
            val wire = """{"status":"ok","activeDisplayId":$id,"canConfigure":true,"canSetFps":true,
                "videoWidth":1920,"videoHeight":1080,"videoFps":60,
                "displays":[{"id":11,"ready":false,"kind":"physical"},
                            {"id":12,"ready":true,"kind":"physical"}]}"""
            for (raw in listOf(wire, wire.replace("ok", "not-ready"))) {
                val snapshot = requireNotNull(DisplayInventory.parse(raw))
                assertNull(snapshot.activeId)
                assertEquals(listOf("11", "12"), snapshot.displays.map { it.id })
                assertFalse(snapshot.canConfigure || snapshot.canSetFps)
            }
        }
    }

    @Test fun incompletePendingKeepsRowsButCannotArmOrConfigure() {
        val wire = """{"status":"ok","activeDisplayId":7,"pendingDisplayId":7,"switchGeneration":12,
            "firstFrame":0,"canSelect":true,"canConfigure":true,"canSetFps":true,
            "videoWidth":1920,"videoHeight":1080,"videoFps":60,
            "displays":[{"id":7,"ready":true,"kind":"physical","selectable":true}]}"""
        val valid = requireNotNull(DisplayInventory.parse(wire))
        assertTrue(valid.canConfigure && valid.canSetFps)
        assertEquals(0L, valid.firstFrame)
        for (raw in listOf(wire.replace("Generation\":12", "Generation\":0"),
            wire.replace("Frame\":0", "Frame\":4294967296"),
            wire.replace("pendingDisplayId\":7", "pendingDisplayId\":8"),
            wire.replace("canConfigure\":true", "canConfigure\":false"))) {
            val inventory = requireNotNull(DisplayInventory.parse(raw))
            assertEquals("7", inventory.displays.single().id)
            assertFalse(inventory.canConfigure || inventory.canSetFps || inventory.available)
            assertFalse(inventory.displays.single().selectable)
            val flow = DisplayInventory.Flow("list", null, null)
            flow.advance(inventory)
            assertFalse(flow.present)
        }
    }

    @Test fun onlyHostOwnedDisplaysCanBeRemoved() {
        val wire = """{"status":"pending","activeDisplayId":42,"pendingDisplayId":17,
            "switchGeneration":99,"firstFrame":1874,"canCreate":false,"canSelect":false,
            "displays":[{"id":42,"name":"Internal","kind":"physical","ready":true,
            "removable":true,"selectable":true},{"id":17,"kind":"virtual","name":"V",
            "ready":true,"selectable":true,"removable":true}]}"""
        val inventory = requireNotNull(DisplayInventory.parse(wire))
        assertFalse(inventory.canCreate)
        assertFalse(inventory.displays.first().removable)
        assertTrue(inventory.displays.last().removable)
        assertTrue(inventory.displays.none { it.selectable })
        assertEquals("42", inventory.activeId)
        assertEquals("17", inventory.pendingId)
        assertEquals(99, inventory.generation)
        assertEquals(1874L, inventory.firstFrame)
        val fractional = requireNotNull(DisplayInventory.parse(wire.replace("\"name\":\"V\"", "\"name\":\"V\",\"refreshRate\":59.94")))
        assertEquals(59.94, fractional.displays.last().refreshRate, 0.001)
        val flow = DisplayInventory.Flow("select", "17", null)
        flow.advance(inventory)
        assertTrue(flow.present)
        flow.advance(inventory)
        assertFalse(flow.present)
        flow.advance(inventory.copy(activeId = "17", pendingId = null, settled = true))
        assertFalse(flow.busy)
        assertFalse(flow.failed)
        assertNull(DisplayInventory.parse(wire.replace("\"id\":17", "\"id\":42")))
        assertNull(DisplayInventory.parse(wire.replace("pending\"", "denied\"")))
    }

    @Test fun perDeviceAudioAndBitrate() {
        val first = HostStreamProfile(hostKey = "one")
        assertEquals(10_000, first.bitrateKbps)
        assertEquals(28_500, first.copy(resolutionMode = HostResolutionMode.P1080, fps = 120).bitrateKbps)
        val muted = first.copy(playAudioOnPhone = false, bitrateOverrideKbps = 500)
        val resumed = muted.copy(playAudioOnPhone = true)
        assertFalse(muted.playAudioOnPhone)
        assertTrue(resumed.playAudioOnPhone)
        assertEquals(500, resumed.bitrateKbps)
        assertFalse(resumed.muteHostSpeakers)
        assertTrue(HostStreamProfile(hostKey = "two").playAudioOnPhone)
    }

    @Test fun navigationAndLegacySettings() {
        assertEquals(BottomTab.More, BottomTab.activeFor(MobileView.Settings))
        assertEquals(BottomTab.Devices, BottomTab.activeFor(MobileView.PortForward))
        assertEquals(BottomTab.Account, BottomTab.activeFor(MobileView.Accounts))
        assertEquals(TouchInputMode.DirectTouch, TouchInputMode.fromLabel("触屏直连"))
        assertEquals(TouchInputMode.Touchpad, TouchInputMode.fromLabel("触控指针"))
        assertEquals(8, WallpaperChoice.BuiltInPresets.distinctBy { it.id }.size)
        assertEquals("aurora-gradient", WallpaperChoice.Screensavers.first().id)
        assertEquals(listOf("aurora-gradient", "aurora-black", "aurora-gradient-icon", "aurora-black-icon", "aurora-gradient-caps", "aurora-black-caps", "aurora-paper", "aurora-blue"), WallpaperChoice.Screensavers.map { it.id })
        assertFalse(WallpaperChoice.Screensavers.any { cover -> WallpaperChoice.BuiltInPresets.any { it.id == cover.id } })
    }
}
