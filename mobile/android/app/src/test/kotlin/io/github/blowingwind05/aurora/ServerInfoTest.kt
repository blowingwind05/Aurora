// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.model.AuroraDesktop
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import org.junit.Assert.*
import org.junit.Test

class ServerInfoTest {
    private val fields = "<uniqueid> host </uniqueid><hostname> Studio &amp; TV </hostname>" +
        "<PairStatus>1</PairStatus><appversion/>"

    private fun parse(body: String, https: Int = 0, http: Int = 48989) =
        AuroraProtocolClient.parseServerInfoXml(
            "<root status_code='200'>$body</root>".encodeToByteArray(), http, https, 42)

    @Test fun startupHintsRequirePairedHttpsAndPreserveExplicitApp() {
        val hints = "<AuroraDesktopAppId>42</AuroraDesktopAppId><AuroraRtspBatch>1</AuroraRtspBatch>"
        val info = requireNotNull(parse(fields + hints, https = 48984))
        assertEquals(42, info.desktopAppId)
        assertTrue(info.rtspBatch)
        assertEquals(42, info.launchApp(null).id)
        val continuing = AuroraDesktop.copy(id = 73)
        assertSame(continuing, info.launchApp(continuing))
        assertSame(continuing, info.copy(currentGame = continuing.id).launchApp(continuing))
        assertNull(parse(fields + hints + hints, https = 48984))
        for (fallback in listOf(parse(fields + hints), parse(fields, https = 48984),
                parse(fields.replace(">1<", ">0<") + hints, https = 48984),
                parse(fields + hints.replace("42", "2147483648").replace(">1<", ">0<"), https = 48984))) {
            val old = requireNotNull(fallback)
            assertEquals(0, old.desktopAppId)
            assertFalse(old.rtspBatch)
            assertEquals(AuroraDesktop, old.launchApp(null))
        }
    }

    @Test fun sharedSnapshot() {
        val body = fields + "<HttpsPort>50000</HttpsPort><AuroraEncoderStatus>probing</AuroraEncoderStatus>" +
            "<AuroraPower>1</AuroraPower><AuroraSessionPrivacy>1</AuroraSessionPrivacy>" +
            "<AuroraSessionPrivacyDisplayOff>x</AuroraSessionPrivacyDisplayOff>" +
            "<AuroraSessionDisplays>1</AuroraSessionDisplays><AuroraDisplayWidth>2560</AuroraDisplayWidth>" +
            "<AuroraDisplayHeight>1440</AuroraDisplayHeight><ServerCodecModeSupport>257</ServerCodecModeSupport>" +
            "<currentgame>42</currentgame><state>MJOLNIR_SERVER_BUSY</state>"
        val s = requireNotNull(parse(body))
        assertEquals("host", s.uniqueId)
        assertEquals("Studio & TV", s.hostname)
        assertTrue(s.paired && s.encoderProbing && s.supportsPower && s.supportsSessionPrivacy)
        assertTrue(s.supportsSessionDisplays && !s.privacyDisplayOff)
        assertEquals(2560, s.displayWidth)
        assertEquals(1440, s.displayHeight)
        assertEquals(257, s.serverCodecModeSupport)
        assertEquals(42, s.currentGame)
        assertEquals(50000, s.httpsPort)
        assertEquals(49999, parse(body, 49999)?.httpsPort)
    }

    @Test fun defaultsAndBounds() {
        val s = requireNotNull(parse(fields + "<HttpsPort>65536</HttpsPort><currentgame>42</currentgame>" +
            "<AuroraDisplayWidth>0</AuroraDisplayWidth><AuroraDisplayHeight>99999999999</AuroraDisplayHeight>" +
            "<mac>00:00:00:00:00:00</mac>"))
        assertEquals(48984, s.httpsPort)
        assertEquals(1920, s.displayWidth)
        assertEquals(1080, s.displayHeight)
        assertEquals(0, s.currentGame)
        assertTrue(s.privacyDisplayOff)
        assertNull(s.macAddress)
        assertNull(parse(fields, http = 5))
        assertNull(parse(fields, https = 65536))
        val id = "😀".repeat(64)
        assertEquals(id, parse(fields.replace(" host ", id))?.uniqueId)
        assertNull(parse(fields.replace(" host ", id + "a")))
    }

    @Test fun batchOfferIsNeverDuplicatedOrAssumedConfirmed() {
        val legacy = "&corever=1"
        val offer = "$legacy&auroraBatch=1"
        assertEquals(legacy, AuroraProtocolClient.launchExtensions(legacy, false))
        assertEquals(offer, AuroraProtocolClient.launchExtensions(legacy, true))
        for (advertised in listOf(false, true))
            assertEquals(offer, AuroraProtocolClient.launchExtensions(offer, advertised))
    }

    @Test fun rejectAmbiguousIdentity() {
        assertNull(parse(fields + "<PairStatus>0</PairStatus>"))
        assertNull(parse(fields.replace(">1<", "><x>1</x><")))
        assertNull(parse(fields.replace("<appversion/>", "")))
        assertNull(parse(fields.replace(" host ", "　")))
        assertNull(parse(fields.replace("<PairStatus>", "<PairStatus xmlns='urn:x'>")))
        assertNull(parse(fields + " ".repeat(32768)))
        assertFalse(requireNotNull(parse(fields.replace(">1<", ">0<"))).paired)
    }
}
