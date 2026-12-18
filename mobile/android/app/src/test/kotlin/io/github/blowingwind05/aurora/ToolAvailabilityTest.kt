// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.model.MobileView
import org.junit.Assert.assertEquals
import org.junit.Test

class ToolAvailabilityTest {
    @Test fun blockedToolsCannotBeRestoredByNavigation() {
        val blocked = setOf(MobileView.Terminal, MobileView.PortForward, MobileView.FileHub)
        for (view in MobileView.entries) {
            assertEquals(view !in blocked, view.enabled)
            assertEquals(if (view in blocked) MobileView.Devices else view, view.visibleDestination)
        }
    }
}
