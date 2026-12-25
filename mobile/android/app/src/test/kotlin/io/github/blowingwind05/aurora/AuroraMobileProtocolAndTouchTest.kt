// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraVkPlanRepository
import io.github.blowingwind05.aurora.model.BottomTab
import io.github.blowingwind05.aurora.model.HostResolutionMode
import io.github.blowingwind05.aurora.model.MobileView
import io.github.blowingwind05.aurora.model.WallpaperChoice
import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.runBlocking
import java.io.DataInputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.file.Files
import java.security.Signature
import java.util.UUID

class AuroraMobileProtocolAndTouchTest {
    @Test
    fun strictFingerprintBytes() {
        val pin = "aF".repeat(32)
        assertArrayEquals(ByteArray(32) { 0xaf.toByte() }, AuroraNative.certificatePin(pin))
        for (bad in listOf("", pin + " ", pin.dropLast(1), pin.dropLast(1) + "Ｇ", pin.dropLast(1) + "\u0000")) {
            assertNull(AuroraNative.certificatePin(bad))
        }
    }

    @Test
    fun launchUsesOneHostFilteredPlan() {
        val auto = AuroraNative.videoPlan(0, 0x30301, true, true, true, true)
        assertEquals(AuroraNative.VideoPlan(0x3301, 3, true, false), auto)
        val fallback = AuroraNative.videoPlan(3, 0xC0101, true, true, true, true)
        // Sampling is session-wide. A 444 offer must name a single base family.
        assertEquals(AuroraNative.VideoPlan(AuroraNative.VF_H265_MAIN, 2, false, true), fallback)
        val fields = requireNotNull(AuroraNative.launchFields(2580, 1080, 120, fallback.hdr, fallback.yuv444, true, false))
        assertTrue(fields.startsWith("&mode=2580x1080x120&hdrMode=0&chromaSamplingType=1&"))
        assertTrue(fields.contains("&localAudioPlayMode=0&surroundAudioInfo=196610"))
        assertEquals(1, fields.split('&').count { it == "auroraVideoBitrateLimitKbps=150000" })
        assertEquals(2580 to 1080, HostResolutionMode.P1080.resolveDimensions(3440, 1440))
        assertEquals(1920 to 1080, HostResolutionMode.FollowHost.resolveDimensions(1921, 1081))
    }

    @Test
    fun presenceCatalogKeepsEvidenceAndBindingsSeparate() {
        val rows = AuroraNative.mergePresence(listOf(
            AuroraNative.PresenceCandidate("desk", null, false, true, false),
            AuroraNative.PresenceCandidate("desk", "HOST-A", false, true, true),
            AuroraNative.PresenceCandidate("desk", null, true, true, false),
            AuroraNative.PresenceCandidate("saved", "host-a", false, false, false),
            AuroraNative.PresenceCandidate("other", "host-b", true, false, false),
        ))
        assertEquals(listOf(
            AuroraNative.PresenceRow(1, 1, 2, true, true),
            AuroraNative.PresenceRow(4, -1, 4, false, false),
        ), rows)
        assertTrue(AuroraNative.mergePresence(emptyList()).isEmpty())
    }

    @Test
    fun clientGrantSignsChallengeAndSendsDerCertificate() = runBlocking {
        val dir = Files.createTempDirectory("aurora-grant").toFile()
        try {
            val store = AuroraIdentityStore(dir)
            val client = AuroraProtocolClient(store)
            val identity = store.loadOrCreate()
            val challenge = ByteArray(96) { (it + 1).toByte() }
            val scope = java.security.MessageDigest.getInstance("SHA-256").digest(
                requireNotNull(AuroraNative.grantScope(9007199254740993L, "network".toByteArray(),
                    "host-node".toByteArray(), "client-node".toByteArray())))
            assertEquals("1de9b05ddd65cf3820f2fd028e322d0f1dc45d1c035f6c9236b698f842f45645",
                scope.joinToString("") { "%02x".format(it) })
            scope.copyInto(challenge, 64)
            val hostDigest = challenge.copyOfRange(32, 64)
            val key = ByteArray(32) { 42 }
            ServerSocket(0, 1, InetAddress.getByName("127.0.0.1")).use { server ->
                server.soTimeout = 5000
                val reply = async(Dispatchers.IO) { client.performLoopbackClientGrant(server.localPort, key, scope) }
                server.accept().use { socket ->
                    socket.soTimeout = 5000
                    val input = DataInputStream(socket.getInputStream())
                    val out = socket.getOutputStream()
                    val nonce = ByteArray(32) { 17 }
                    out.write(nonce)
                    val mac = javax.crypto.Mac.getInstance("HmacSHA256")
                    mac.init(javax.crypto.spec.SecretKeySpec(key, "HmacSHA256"))
                    mac.update("AURORA/PAIR/DIAL/1".toByteArray())
                    val proof = ByteArray(32).also(input::readFully)
                    assertTrue(mac.doFinal(nonce).contentEquals(proof))
                    val request = "AURORA/AUTH/1\n".toByteArray()
                    assertTrue(request.contentEquals(ByteArray(request.size).also(input::readFully)))
                    val routes = ByteArray(98)
                    routes[0] = 3
                    hostDigest.copyInto(routes, 1)
                    out.write(byteArrayOf(4) + challenge + routes)
                    val certSize = input.readUnsignedShort()
                    val signatureSize = input.readUnsignedShort()
                    assertTrue(identity.certificateDer.contentEquals(ByteArray(certSize).also(input::readFully)))
                    val verifier = Signature.getInstance("SHA256withRSA")
                    verifier.initVerify(identity.certificate)
                    verifier.update(AuroraNative.buildClientProofTranscript(challenge, identity.certificateSha256))
                    assertTrue(verifier.verify(ByteArray(signatureSize).also(input::readFully)))
                    out.write(5)
                }
                assertTrue(reply.await()?.accepted == true)
            }
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test
    fun presencePacket_roundTripAndDotNetGuidEndianness() {
        val nonce = ByteArray(16) { (it + 1).toByte() }
        val req = AuroraNative.encodePresenceRequest(nonce)
        assertEquals(192, req.size)
        assertEquals("AURORA/PRESENCE/1", String(req, 0, 17, Charsets.US_ASCII))
        assertEquals(1, req[17].toInt())

        val reply = req.copyOf()
        reply[17] = 2
        val remoteUuid = UUID.fromString("00112233-4455-6677-8899-aabbccddeeff")
        val rfcBytes = ByteBuffer.allocate(16).order(ByteOrder.BIG_ENDIAN)
            .putLong(remoteUuid.mostSignificantBits)
            .putLong(remoteUuid.leastSignificantBits)
            .array()
        rfcBytes.reverse(0, 4)
        val t4 = rfcBytes[4]; rfcBytes[4] = rfcBytes[5]; rfcBytes[5] = t4
        val t6 = rfcBytes[6]; rfcBytes[6] = rfcBytes[7]; rfcBytes[7] = t6
        System.arraycopy(rfcBytes, 0, reply, 34, 16)
        reply[50] = 1 // Windows
        reply[51] = 1 // Hosting = true
        val nameUtf8 = "书房主机".toByteArray(Charsets.UTF_8)
        System.arraycopy(nameUtf8, 0, reply, 52, nameUtf8.size)

        val decoded = AuroraNative.decodePresenceReply(
            replyPacket = reply,
            requestPacket = req,
            localUuid = "ffffffff-ffff-ffff-ffff-ffffffffffff",
            fallbackAddress = "192.168.1.36",
        )
        assertNotNull(decoded)
        assertEquals("00112233-4455-6677-8899-aabbccddeeff", decoded!!.uuid)
        assertEquals("windows", decoded.platform)
        assertTrue(decoded.hosting)
        assertEquals("书房主机", decoded.name)
        assertEquals("", decoded.wallpaperRevision)
        assertEquals("AWP1", String(req, 34, 4, Charsets.US_ASCII))
        "AWP1".encodeToByteArray().copyInto(reply, 180)
        ByteBuffer.wrap(reply).putLong(184, 0x00112233abcdef89L)
        val versioned = requireNotNull(AuroraNative.decodePresenceReply(reply, req, "", "192.168.1.36"))
        assertEquals("00112233abcdef89", versioned.wallpaperRevision)
        assertEquals(decoded.name, versioned.name)
        fun readName(name: String): String? {
            reply.fill(0, 52)
            name.encodeToByteArray().copyInto(reply, 52)
            return AuroraNative.decodePresenceReply(reply, req, "", "192.168.1.36")?.name
        }
        assertEquals("书房|🖥️", readName("　书房|🖥️　"))
        assertEquals("192.168.1.36", readName("A\tB"))
        assertEquals("192.168.1.36", readName("A\u0000B"))
        assertNull(AuroraNative.decodePresenceReply(reply, req, decoded.uuid, "192.168.1.36"))
    }

    @Test
    fun identityStore_generatesValidX509AndSignsClientProofTranscript() {
        val tmpDir = Files.createTempDirectory("aurora-id-test").toFile()
        try {
            val store = AuroraIdentityStore(tmpDir)
            val id = store.loadOrCreate()
            assertEquals(32, id.certificateSha256.size)
            assertTrue(String(id.certificatePem).contains("BEGIN CERTIFICATE"))

            val challenge = ByteArray(96) { 0x5A }
            val transcript = AuroraNative.buildClientProofTranscript(challenge, id.certificateSha256)
            assertEquals(150, transcript.size)

            val sigBytes = store.signSha256Rsa(transcript)
            val verifier = Signature.getInstance("SHA256withRSA")
            verifier.initVerify(id.certificate.publicKey)
            verifier.update(transcript)
            assertTrue(verifier.verify(sigBytes))
        } finally {
            tmpDir.deleteRecursively()
        }
    }

    @Test
    fun viewportAndTouchpadPhysics_accurateMappingAndSubpixelAccumulation() {
        val vp = AuroraNative.computeViewport(2400f, 1080f, 1920, 1080, 1f, 0f, 0f)
        assertEquals(240f, vp.x, 0.5f)
        assertEquals(1920f, vp.width, 0.5f)

        val centerTouch = AuroraNative.mapDirectTouch(vp, 1200f, 540f)
        assertTrue(centerTouch.insideVideo)
        assertTrue(centerTouch.normX in 32766..32769)

        val pillarboxTouch = AuroraNative.mapDirectTouch(vp, 50f, 540f)
        assertFalse(pillarboxTouch.insideVideo)

        AuroraNative.touchpadReset(1.35f)
        var sumDx = 0
        repeat(10) {
            sumDx += AuroraNative.touchpadStep(0.25f, 0f, 16f, 1920, 800f).dx
        }
        assertTrue("Sub-pixel movements must accumulate into positive cursor movement", sumDx >= 4)
    }

    @Test
    fun wolMagicPacket_andVkWheelSprintLock_workDeterministically() {
        val pkt = AuroraNative.buildWolMagicPacket("D8:BB:C1:4A:82:19")
        assertNotNull(pkt)
        assertEquals(102, pkt!!.size)
        for (i in 0 until 6) assertEquals(0xFF.toByte(), pkt[i])
        assertEquals(0xD8.toByte(), pkt[6])
        assertEquals(0x19.toByte(), pkt[11])
        assertEquals(0xD8.toByte(), pkt[96])

        assertNull(AuroraNative.buildWolMagicPacket("00:00:00:00:00:00"))
        assertNull(AuroraNative.buildWolMagicPacket("invalid-mac"))

        // Deadzone -> 0
        assertEquals(0, AuroraNative.resolveVkWheel(0.05f, -0.05f))
        // Forward walk -> W only
        val walkMask = AuroraNative.resolveVkWheel(0f, -0.55f)
        assertEquals(AuroraNative.VK_WHEEL_W, walkMask)
        // Outer push beyond ring forward-right -> W + D + Sprint Shift!
        val sprintMask = AuroraNative.resolveVkWheel(0.95f, -0.95f)
        assertTrue((sprintMask and AuroraNative.VK_WHEEL_W) != 0)
        assertTrue((sprintMask and AuroraNative.VK_WHEEL_D) != 0)
        assertTrue((sprintMask and AuroraNative.VK_WHEEL_SPRINT) != 0)
    }

    @Test
    fun moonlightCodecMasks_opusHead_andVkPlanJsonRoundTrip() {
        val mask = AuroraNative.buildVideoFormatMask(
            codecPref = 0,
            hdr10 = true,
            yuv444 = true,
            hwAv1 = true,
            hwHevc = true,
        )
        // Must include H264 (0x0001), H264_444 (0x0004), HEVC_MAIN10 (0x0200), HEVC_444_10 (0x0800), AV1_10 (0x2000), AV1_444_10 (0x8000)
        assertTrue((mask and 0x0001) != 0)
        assertTrue((mask and 0x0004) != 0)
        assertTrue((mask and 0x0800) != 0)
        assertTrue((mask and 0x8000) != 0)

        val opusStereo = AuroraNative.buildOpusHead(channels = 2, sampleRate = 48000)
        assertEquals(19, opusStereo.size)
        assertEquals("OpusHead", String(opusStereo, 0, 8, Charsets.US_ASCII))
        assertEquals(2, opusStereo[9].toInt())

        val preset = AuroraVkPlanRepository.fallbackPresets().first()
        val exported = AuroraVkPlanRepository.exportPresetJson(preset)
        val reimported = AuroraVkPlanRepository.importPresetJson(exported)
        assertNotNull(reimported)
        assertEquals(preset.id, reimported!!.id)
        assertEquals(preset.controls.size, reimported.controls.size)
    }

    @Test
    fun navigationAndWallpapers_matchVisualSpec() {
        assertEquals(8, WallpaperChoice.BuiltInPresets.size)
        assertEquals("教会山极光", WallpaperChoice.BuiltInPresets.first().title)
        assertEquals(BottomTab.Devices, BottomTab.activeFor(MobileView.Terminal))
        assertEquals(BottomTab.Devices, BottomTab.activeFor(MobileView.PortForward))
        assertEquals(BottomTab.Devices, BottomTab.activeFor(MobileView.FileHub))
        assertEquals(BottomTab.More, BottomTab.activeFor(MobileView.More))
        assertEquals(BottomTab.More, BottomTab.activeFor(MobileView.About))
        assertEquals(BottomTab.Account, BottomTab.activeFor(MobileView.Accounts))
        assertEquals("abc", AuroraProtocolClient.extractXmlTag("<root><uniqueid>abc</uniqueid></root>", "uniqueid"))
    }

    @Test
    fun perHostResolutionAndServerCodecModeBitmasks_matchSunshineWireContract() {
        // Real RTX 4060 Laptop GPU `ServerCodecModeSupport = 2032385` (0x1F0301) from Bundled Sunshine
        val rtxHost = AuroraDevice(
            id = "host-rtx4060",
            name = "LAPTOP-AVALON",
            online = true,
            serverCodecModeSupport = 2032385,
        )
        assertTrue(rtxHost.hostSupportsHevc)
        assertTrue(rtxHost.hostSupportsAv1)
        assertTrue(rtxHost.hostSupportsHdr10)
        assertTrue(rtxHost.hostSupportsYuv444)

        val h264OnlyHost = AuroraDevice(
            id = "host-basic",
            name = "LegacyPC",
            online = true,
            serverCodecModeSupport = 1,
        )
        assertFalse(h264OnlyHost.hostSupportsHevc)
        assertFalse(h264OnlyHost.hostSupportsAv1)
        assertFalse(h264OnlyHost.hostSupportsHdr10)
        assertFalse(h264OnlyHost.hostSupportsYuv444)

        assertEquals(3840 to 2160, HostResolutionMode.FollowHost.resolveDimensions(3840, 2160))
        assertEquals(1920 to 1080, HostResolutionMode.P1080.resolveDimensions(3840, 2160))
        val (fitW, fitH) = HostResolutionMode.FitScreen.resolveDimensions(3840, 2160, 2760, 1256)
        assertEquals(0, fitW % 2)
        assertEquals(0, fitH % 2)
        assertTrue(fitW > fitH)
    }
}
