// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.RouteKindLabel
import java.util.Locale

internal fun streamPathBadge(
    route: RouteKindLabel,
    host: String,
    tailnetLabel: () -> String = { RouteKindLabel.TailnetRelay.badge },
): String = when (route) {
    RouteKindLabel.TailnetRelay -> tailnetLabel()
    RouteKindLabel.PublicIpv6 -> route.badge
    RouteKindLabel.LanDirect -> {
        if (':' in host && AuroraNative.isPublicIpv6(host.removeSurrounding("[", "]")))
            RouteKindLabel.PublicIpv6.badge else route.badge
    }
}

internal fun receiveReading(sample: AuroraNative.ReceiveStats?): String =
    if (sample == null) "— FPS · — Mbps"
    else String.format(Locale.ROOT, "%.1f FPS · %.2f Mbps",
        sample.fpsHundredths / 100.0, sample.receivedKbps / 1000.0)
