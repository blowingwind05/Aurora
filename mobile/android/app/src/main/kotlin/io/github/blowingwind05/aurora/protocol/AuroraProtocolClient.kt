// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.network.DirectSockets
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.AuroraDesktop
import io.github.blowingwind05.aurora.model.SunshineAppEntry
import io.github.blowingwind05.aurora.model.PowerActionKind
import io.github.blowingwind05.aurora.core.PrivacySession
import android.os.Build
import android.util.Log
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.File
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.LinkOption
import java.nio.file.StandardCopyOption
import java.io.StringReader
import java.math.BigInteger
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Socket
import java.net.URL
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.KeyFactory
import java.security.KeyPairGenerator
import java.security.KeyStore
import java.security.MessageDigest
import java.security.PrivateKey
import java.security.SecureRandom
import java.security.Signature
import java.security.cert.CertificateException
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import java.security.spec.PKCS8EncodedKeySpec
import java.text.SimpleDateFormat
import java.util.Base64
import java.util.Date
import java.util.Locale
import java.util.TimeZone
import java.util.UUID
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.KeyManagerFactory
import javax.net.ssl.SSLContext
import javax.net.ssl.TrustManager
import javax.net.ssl.X509TrustManager
import javax.xml.parsers.DocumentBuilderFactory
import org.w3c.dom.Element
import org.xml.sax.InputSource

internal fun InputStream.readCoverBounded(limit: Int): ByteArray? {
    val out = ByteArrayOutputStream()
    val buffer = ByteArray(8192)
    while (true) {
        val n = read(buffer, 0, minOf(buffer.size, limit + 1 - out.size()))
        if (n < 0) break
        if (n == 0 || out.size() + n > limit) return null
        out.write(buffer, 0, n)
    }
    return out.toByteArray().takeIf { it.isNotEmpty() }
}

internal fun readCoverBytes(file: File): ByteArray? = runCatching {
    val limit = AuroraNative.wallpaperLimits[0]
    if (!Files.isRegularFile(file.toPath(), LinkOption.NOFOLLOW_LINKS) || file.length() !in 1L..limit.toLong())
        return null
    file.inputStream().use { it.readCoverBounded(limit) }
}.getOrNull()

/** Private, original JPEG bytes. Neither the route nor the privacy screensaver identifies a cover. */
internal class DesktopCoverCache<T : Any>(
    directory: File, account: String, server: String, pin: String,
    private val decode: (ByteArray) -> T?,
) {
    private fun digest(bytes: ByteArray) = MessageDigest.getInstance("SHA-256").digest(bytes)
        .joinToString("") { "%02X".format(Locale.ROOT, it) }

    val key = digest(listOf(account, server.lowercase(), pin.lowercase())
        .joinToString("") { "${it.length}:$it" }.encodeToByteArray())
    private val file = File(directory, "$key.jpg")
    fun exists() = Files.isRegularFile(file.toPath(), LinkOption.NOFOLLOW_LINKS) &&
        file.length() in 1L..AuroraNative.wallpaperLimits[0].toLong()
    var revision = ""
        private set

    fun read(): T? {
        revision = ""
        return runCatching {
            val bytes = readCoverBytes(file) ?: return null
            decode(bytes)?.also { revision = digest(bytes) }
        }.getOrNull()
    }

    var confirmed = false
        private set

    // null = unavailable (try next route), empty = HTTP 204 (stop).
    suspend fun refresh(routes: List<suspend (String) -> ByteArray?>): T? {
        confirmed = false
        for (fetch in routes) {
            currentCoroutineContext().ensureActive()
            val bytes = try {
                fetch(revision)
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (_: java.io.IOException) {
                null
            } ?: continue
            currentCoroutineContext().ensureActive()
            if (bytes.isEmpty()) {
                confirmed = revision.isNotEmpty()
                if (confirmed) return null
                continue
            }
            if (bytes.size > AuroraNative.wallpaperLimits[0]) continue
            val nextRevision = digest(bytes)
            if (nextRevision == revision) {
                confirmed = true
                return null
            }
            val image = decode(bytes) ?: continue
            val parent = file.parentFile ?: return null
            parent.mkdirs()
            val temp = File.createTempFile("cover-", ".tmp", parent)
            try {
                temp.writeBytes(bytes)
                currentCoroutineContext().ensureActive()
                Files.move(temp.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
                revision = nextRevision
                confirmed = true
                return image
            } finally {
                temp.delete()
            }
        }
        return null
    }
}

/**
 * Self-contained DER ASN.1 X.509 v3 certificate generator & store for Moonlight/Aurora mTLS identity.
 */
class AuroraIdentityStore(private val storageDir: File) {

    data class ClientIdentity(
        val certificate: X509Certificate,
        val certificateDer: ByteArray,
        val certificatePem: ByteArray,
        val certificateSha256: ByteArray,
        val privateKey: PrivateKey,
        val localPresenceUuid: String,
    )

    private val random = SecureRandom()
    @Volatile private var cached: ClientIdentity? = null

    fun loadOrCreate(): ClientIdentity = checkNotNull(load(create = true))

    // Companion discovery must not mint or replace a pairing identity.
    internal fun loadExisting(): ClientIdentity? = load(create = false)

    private fun load(create: Boolean): ClientIdentity? {
        cached?.let { return it }
        synchronized(this) {
            cached?.let { return it }
            if (create) storageDir.mkdirs()
            val certFile = File(storageDir, "client_cert.der")
            val keyFile = File(storageDir, "client_key.pkcs8")
            val uuidFile = File(storageDir, "presence_uuid.txt")
            if (!create && (!certFile.isFile || !keyFile.isFile || !uuidFile.isFile)) return null

            val presenceUuid = if (uuidFile.isFile) {
                uuidFile.readText().trim().ifEmpty { UUID.randomUUID().toString() }
            } else {
                UUID.randomUUID().toString().also { uuidFile.writeText(it) }
            }

            if (certFile.isFile && keyFile.isFile) {
                runCatching {
                    val certBytes = certFile.readBytes()
                    val keyBytes = keyFile.readBytes()
                    val cf = CertificateFactory.getInstance("X.509")
                    val cert = cf.generateCertificate(certBytes.inputStream()) as X509Certificate
                    val kf = KeyFactory.getInstance("RSA")
                    val priv = kf.generatePrivate(PKCS8EncodedKeySpec(keyBytes))
                    return buildIdentity(cert, certBytes, priv, presenceUuid).also { cached = it }
                }
            }

            if (!create) return null
            val kpg = KeyPairGenerator.getInstance("RSA")
            kpg.initialize(2048, random)
            val kp = kpg.generateKeyPair()
            val certDer = generateSelfSignedX509Der(kp.public.encoded, kp.private)
            val cf = CertificateFactory.getInstance("X.509")
            val cert = cf.generateCertificate(certDer.inputStream()) as X509Certificate

            certFile.writeBytes(certDer)
            keyFile.writeBytes(kp.private.encoded)
            return buildIdentity(cert, certDer, kp.private, presenceUuid).also { cached = it }
        }
    }

    fun signSha256Rsa(data: ByteArray, id: ClientIdentity = loadOrCreate()): ByteArray {
        val sig = Signature.getInstance("SHA256withRSA")
        sig.initSign(id.privateKey)
        sig.update(data)
        return sig.sign()
    }

    private fun buildIdentity(
        cert: X509Certificate,
        certDer: ByteArray,
        privateKey: PrivateKey,
        uuid: String,
    ): ClientIdentity {
        val b64 = Base64.getMimeEncoder(64, "\n".toByteArray()).encodeToString(certDer)
        val pem = "-----BEGIN CERTIFICATE-----\n$b64\n-----END CERTIFICATE-----\n".toByteArray(Charsets.US_ASCII)
        val sha256 = MessageDigest.getInstance("SHA-256").digest(certDer)
        return ClientIdentity(cert, certDer, pem, sha256, privateKey, uuid)
    }

    private fun generateSelfSignedX509Der(spkiDer: ByteArray, privateKey: PrivateKey): ByteArray {
        // Minimal RFC 5280 X.509 v3 TBSCertificate for CN=NVIDIA GameStream Client
        val serial = BigInteger(64, random).abs().max(BigInteger.ONE).toByteArray()
        val algSha256Rsa = derSeq(
            derOid(byteArrayOf(0x2A, 0x86.toByte(), 0x48, 0x86.toByte(), 0xF7.toByte(), 0x0D, 0x01, 0x01, 0x0B)),
            byteArrayOf(0x05, 0x00),
        )
        val cnAttr = derSet(
            derSeq(
                derOid(byteArrayOf(0x55, 0x04, 0x03)),
                derUtf8("NVIDIA GameStream Client"),
            )
        )
        val name = derSeq(cnAttr)
        val fmt = SimpleDateFormat("yyMMddHHmmss'Z'", Locale.US).apply {
            timeZone = TimeZone.getTimeZone("UTC")
        }
        val now = System.currentTimeMillis()
        val notBefore = derUtcTime(fmt.format(Date(now - 86_400_000L)))
        val notAfter = derUtcTime(fmt.format(Date(now + 20L * 365 * 86_400_000L)))
        val validity = derSeq(notBefore, notAfter)
        val versionV3 = derExplicit(0, derInt(byteArrayOf(0x02)))

        val tbs = derSeq(
            versionV3,
            derInt(serial),
            algSha256Rsa,
            name,
            validity,
            name,
            spkiDer,
        )
        val signer = Signature.getInstance("SHA256withRSA")
        signer.initSign(privateKey)
        signer.update(tbs)
        val signatureBytes = signer.sign()

        return derSeq(tbs, algSha256Rsa, derBitString(signatureBytes))
    }

    private fun derLen(len: Int): ByteArray {
        if (len < 128) return byteArrayOf(len.toByte())
        val bytes = ByteArrayOutputStream()
        var v = len
        val stack = ArrayList<Byte>()
        while (v > 0) {
            stack.add((v and 0xFF).toByte())
            v = v ushr 8
        }
        bytes.write(0x80 or stack.size)
        for (i in stack.indices.reversed()) bytes.write(stack[i].toInt())
        return bytes.toByteArray()
    }

    private fun derTlv(tag: Int, content: ByteArray): ByteArray {
        val out = ByteArrayOutputStream()
        out.write(tag)
        out.write(derLen(content.size))
        out.write(content)
        return out.toByteArray()
    }

    private fun derSeq(vararg items: ByteArray): ByteArray {
        val body = ByteArrayOutputStream()
        items.forEach { body.write(it) }
        return derTlv(0x30, body.toByteArray())
    }

    private fun derSet(vararg items: ByteArray): ByteArray {
        val body = ByteArrayOutputStream()
        items.forEach { body.write(it) }
        return derTlv(0x31, body.toByteArray())
    }

    private fun derExplicit(tagNum: Int, inner: ByteArray): ByteArray = derTlv(0xA0 or tagNum, inner)
    private fun derInt(raw: ByteArray): ByteArray = derTlv(0x02, raw)
    private fun derOid(raw: ByteArray): ByteArray = derTlv(0x06, raw)
    private fun derUtf8(text: String): ByteArray = derTlv(0x0C, text.toByteArray(Charsets.UTF_8))
    private fun derUtcTime(ascii: String): ByteArray = derTlv(0x17, ascii.toByteArray(Charsets.US_ASCII))
    private fun derBitString(bits: ByteArray): ByteArray {
        val prefixed = ByteArray(bits.size + 1)
        prefixed[0] = 0
        System.arraycopy(bits, 0, prefixed, 1, bits.size)
        return derTlv(0x03, prefixed)
    }
}

/**
 * Full Aurora wire protocol client:
 * - LAN UDP 48988 `AURORA/PRESENCE/1` discovery
 * - Tailscale TCP 43826 `ClientGrant` (`AURORA/AUTH/1`), `HostRoutes` (`AURORA/CERT/2`), & `Pair`
 * - GameStream `/serverinfo` HTTP probe (48989) & Pinned mTLS HTTPS control (48984)
 */
class AuroraProtocolClient(
    private val identityStore: AuroraIdentityStore,
) {
    private val random = SecureRandom()

    data class LanPresenceHit(
        val address: String,
        val presenceUuid: String,
        val name: String,
        val platform: String,
        val hosting: Boolean,
        val wallpaperRevision: String,
    )

    data class ServerInfoSnapshot(
        val uniqueId: String,
        val hostname: String,
        val appVersion: String = "7.1.431.-1",
        val paired: Boolean,
        val encoderProbing: Boolean,
        val supportsPower: Boolean,
        val supportsSessionPrivacy: Boolean,
        val privacyDisplayOff: Boolean = true,
        val supportsSessionDisplays: Boolean,
        val displayWidth: Int,
        val displayHeight: Int,
        val rttMs: Int,
        val httpPort: Int = AuroraNative.GAMESTREAM_HTTP_PORT,
        val httpsPort: Int = AuroraNative.GAMESTREAM_HTTPS_PORT,
        val gfeVersion: String = "3.23.0.74",
        val serverCodecModeSupport: Int = 0x0001,
        val currentGame: Int = 0,
        val macAddress: String? = null,
        val desktopAppId: Int = 0,
        val rtspBatch: Boolean = false,
    ) {
        // Explicit selections include the app already bound to a resuming session.
        internal fun launchApp(requested: SunshineAppEntry?): SunshineAppEntry =
            requested ?: if (paired && desktopAppId > 0) AuroraDesktop.copy(id = desktopAppId) else AuroraDesktop
    }


    data class StreamLaunchResult(
        val sessionUrl0: String, val riKey16: ByteArray, val riKeyId: Int, val riIv16: ByteArray,
        // Sunshine does not echo the ID. Only the subsequent paired status POST confirms ownership.
        val safetySessionId: String? = null,
        val mediaPath: Long = 0L,
    )

    data class GrantExchangeResult(
        val accepted: Boolean,
        val hostCertSha256Hex: String,
        val publicIpv6Candidates: List<String>,
        val terminal: Boolean = false,
    )

    suspend fun scanLanPresence(timeoutMs: Int = 900, onHit: suspend (LanPresenceHit) -> Unit = {}): List<LanPresenceHit> = withContext(Dispatchers.IO) {
        val identity = identityStore.loadOrCreate()
        val nonce = ByteArray(16).also { random.nextBytes(it) }
        val requestPkt = AuroraNative.encodePresenceRequest(nonce)

        scanLanReplies(requestPkt, timeoutMs, onHit) { source, packet ->
            val decoded = AuroraNative.decodePresenceReply(
                replyPacket = packet,
                requestPacket = requestPkt,
                localUuid = identity.localPresenceUuid,
                fallbackAddress = source,
            ) ?: return@scanLanReplies null
            LanPresenceHit(
                address = source,
                presenceUuid = decoded.uuid,
                name = decoded.name,
                platform = decoded.platform,
                hosting = decoded.hosting,
                wallpaperRevision = decoded.wallpaperRevision,
            )
        }.distinctBy { it.address }.take(128)
    }

    suspend fun probeServerInfo(
        host: String,
        httpPort: Int = AuroraNative.GAMESTREAM_HTTP_PORT,
        timeoutMs: Int = 1100,
    ): ServerInfoSnapshot? = withContext(Dispatchers.IO) {
        probeSinglePort(host, httpPort, timeoutMs)
            ?: if (httpPort == AuroraNative.GAMESTREAM_HTTP_PORT) probeSinglePort(host, 47989, timeoutMs) else null
    }

    /**
     * Queries `/serverinfo` over mTLS HTTPS (48984) for an already-paired host:
     * - Verifies that the host still authorizes our client certificate (`PairStatus == 1`)
     * - Retrieves HTTPS-only host attributes (`AuroraDisplayWidth`, `AuroraDisplayHeight`, `mac`)
     */
    suspend fun probePairedServerInfo(
        host: String,
        httpsPort: Int = AuroraNative.GAMESTREAM_HTTPS_PORT,
        expectedCertSha256Hex: String,
        httpPortFallback: Int = AuroraNative.GAMESTREAM_HTTP_PORT,
        timeoutMs: Int = 2500,
        boundIdentity: AuroraIdentityStore.ClientIdentity? = null,
        onPinMismatch: (() -> Unit)? = null,
        launchTls: LaunchTls? = null,
        onUnauthorized: (() -> Unit)? = null,
    ): ServerInfoSnapshot? = withContext(Dispatchers.IO) {
        val identity = boundIdentity ?: identityStore.loadOrCreate()
        val startNs = System.nanoTime()
        val raw = httpsPinnedRequest(
            host = host,
            httpsPort = httpsPort,
            expectedCertSha256Hex = expectedCertSha256Hex,
            method = "GET",
            path = "serverinfo",
            query = "",
            timeoutMs = timeoutMs,
            boundIdentity = identity,
            uniqueId = clientUniqueIdHex(identity),
            responseLimit = AuroraNative.serverInfoLimit(),
            onPinMismatch = onPinMismatch, launchTls = launchTls, onUnauthorized = onUnauthorized,
            streamProbe = true,
        ) ?: return@withContext null
        val rttMs = ((System.nanoTime() - startNs) / 1_000_000L).toInt().coerceAtLeast(1)
        parseServerInfoXml(raw, httpPortFallback, httpsPort, rttMs, onUnauthorized).also {
            TraceLog.event("https", "parsed", "peer" to TraceLog.peer(host), "ok" to (it != null),
                "paired" to (it?.paired == true), "ms" to rttMs)
        }
    }

    private fun probeSinglePort(
        host: String,
        httpPort: Int,
        timeoutMs: Int,
    ): ServerInfoSnapshot? = runCatching {
        val startNs = System.nanoTime()
        val formattedHost = if (host.contains(':') && !host.startsWith("[")) "[$host]" else host
        val url = URL("http://$formattedHost:$httpPort/serverinfo")
        val conn = (DirectSockets.open(url) as HttpURLConnection).apply {
            connectTimeout = timeoutMs
            readTimeout = timeoutMs
            requestMethod = "GET"
            setRequestProperty("Accept-Encoding", "identity")
            setRequestProperty("Connection", "close")
        }
        val peer = TraceLog.peer(host)
        TraceLog.event("http", "probe", "peer" to peer, "timeoutMs" to timeoutMs)
        val status = conn.responseCode
        TraceLog.event("http", "response", "peer" to peer, "status" to status,
            "ms" to (System.nanoTime() - startNs) / 1_000_000L)
        if (status != 200) return@runCatching null
        val raw = conn.inputStream.use { input ->
            val bytes = ByteArray(AuroraNative.serverInfoLimit() + 1)
            var size = 0
            while (size < bytes.size) {
                val n = input.read(bytes, size, bytes.size - size)
                if (n < 0) break
                size += n
            }
            bytes.copyOf(size)
        }
        val rttMs = ((System.nanoTime() - startNs) / 1_000_000L).toInt().coerceAtLeast(1)
        parseServerInfoXml(raw, httpPort, 0, rttMs).also {
            TraceLog.event("http", "parsed", "peer" to peer, "ok" to (it != null), "ms" to rttMs)
        }
    }.onFailure { TraceLog.fault("http", "probe", it) }.getOrNull()

    /**
     * Executes `AURORA/AUTH/1` ClientGrant over local loopback bridge opened via `AuroraTailnet` `pair-open`.
     */
    suspend fun performLoopbackClientGrant(
        localPort: Int,
        bridgeKey32: ByteArray,
        expectedScope: ByteArray,
        expectedHostCertHex: String? = null,
        boundIdentity: AuroraIdentityStore.ClientIdentity? = null,
        current: () -> Boolean = { true },
    ): GrantExchangeResult? = withContext(Dispatchers.IO) {
        if (bridgeKey32.size != 32) return@withContext null
        val identity = boundIdentity ?: identityStore.loadOrCreate()
        fun denied() = GrantExchangeResult(false, "", emptyList(), terminal = true)
        runCatching {
            Socket().use { sock ->
                sock.soTimeout = 4000
                sock.connect(InetSocketAddress("127.0.0.1", localPort), 2500)
                val din = DataInputStream(sock.getInputStream())
                val out = sock.getOutputStream()

                // 1. Read 32-byte bridge challenge and respond with HMAC-SHA256("AURORA/PAIR/DIAL/1" || challenge)
                val bridgeChallenge = ByteArray(32)
                din.readFully(bridgeChallenge)
                val mac = Mac.getInstance("HmacSHA256")
                mac.init(SecretKeySpec(bridgeKey32, "HmacSHA256"))
                val dialProof = mac.doFinal(requireNotNull(AuroraNative.dialProofMessage(bridgeChallenge)))

                out.write(dialProof)
                out.write(AuroraNative.grantRequest() ?: return@withContext null)
                out.flush()

                // 2. Read GrantChallenge frame (195 bytes starting with 0x04)
                val first = din.read()
                if (first != 4) return@withContext if (AuroraNative.grantTerminal(first)) denied() else null
                val frame = ByteArray(195)
                frame[0] = first.toByte()
                din.readFully(frame, 1, frame.size - 1)
                val addresses = AuroraNative.grantAddresses(frame) ?: return@withContext null
                val challenge96 = frame.copyOfRange(1, 97)
                if (!MessageDigest.isEqual(expectedScope, challenge96.copyOfRange(64, 96))) return@withContext denied()
                val hostCertHex = challenge96.copyOfRange(32, 64).toHexLower()
                if (!expectedHostCertHex.isNullOrEmpty() && !expectedHostCertHex.equals(hostCertHex, ignoreCase = true)) {
                    return@withContext denied()
                }
                val ipv6List = (addresses.indices step 16).map { offset ->
                    InetAddress.getByAddress(addresses.copyOfRange(offset, offset + 16)).hostAddress
                        ?: return@withContext null
                }

                // 3. Sign 150-byte aurora-client-proof/1 transcript
                val transcript = AuroraNative.buildClientProofTranscript(challenge96, identity.certificateSha256)
                currentCoroutineContext().ensureActive()
                if (!current() || identityStore.loadExisting() !== identity) return@withContext denied()
                val sig = identityStore.signSha256Rsa(transcript, identity)
                val certDer = identity.certificateDer

                currentCoroutineContext().ensureActive()
                if (!current()) return@withContext denied()
                out.write(AuroraNative.grantProof(certDer, sig) ?: return@withContext null)
                out.flush()

                val replyByte = din.read()
                GrantExchangeResult(
                    accepted = AuroraNative.grantAccepted(replyByte),
                    hostCertSha256Hex = hostCertHex,
                    publicIpv6Candidates = ipv6List,
                    terminal = AuroraNative.grantTerminal(replyByte),
                )
            }
        }.getOrNull()
    }

    suspend fun fetchAuroraWallpaper(
        host: String,
        httpsPort: Int,
        expectedCertSha256Hex: String,
        serverUuid: String,
        cachedRevisionSha256: String = "",
        renew: (suspend () -> Boolean)? = null,
    ): ByteArray? = withContext(Dispatchers.IO) {
        if (serverUuid.isBlank() || !isCertificatePin(expectedCertSha256Hex)) return@withContext null
        val identity = runCatching { identityStore.loadExisting() }.getOrNull() ?: return@withContext null
        val query = AuroraNative.wallpaperQuery(cachedRevisionSha256) ?: return@withContext null
        val limits = AuroraNative.wallpaperLimits
        suspend fun get(path: String, args: String, limit: Int) = httpsPinnedRequest(
            host, httpsPort, expectedCertSha256Hex, "GET", path, args,
            timeoutMs = limits[3], boundIdentity = identity, responseLimit = limit,
            uniqueId = identity.certificateSha256.take(8).joinToString("") { "%02X".format(it) },
        )
        val raw = get("serverinfo", "", AuroraNative.serverInfoLimit()) ?: return@withContext null
        val info = parseServerInfoXml(raw, AuroraNative.GAMESTREAM_HTTP_PORT, httpsPort, 0)
        if (info != null && !info.uniqueId.equals(serverUuid, true)) {
            TraceLog.event("cover", "host_mismatch")
            return@withContext null
        }
        if (info?.paired != true) {
            ensureActive()
            val authorized = renew?.invoke() == true
            TraceLog.event("cover", "renew", "ok" to authorized)
            if (!authorized) return@withContext null
        }
        ensureActive()
        get("aurora-wallpaper", query, limits[0]).also {
            TraceLog.event("cover", "download", "bytes" to it?.size)
        }
    }

    suspend fun sendAuroraPower(
        host: String,
        httpsPort: Int,
        expectedCertSha256Hex: String,
        action: PowerActionKind,
    ): Boolean = withContext(Dispatchers.IO) {
        val resp = httpsPinnedRequest(
            host = host,
            httpsPort = httpsPort,
            expectedCertSha256Hex = expectedCertSha256Hex,
            method = "POST",
            path = "aurora-power",
            query = "action=${action.wireAction}",
            includeUniqueId = false,
        )?.toString(Charsets.UTF_8)?.trim()
        resp == "accepted"
    }

    suspend fun sendAuroraPrivacy(
        host: String,
        httpsPort: Int,
        expectedCertSha256Hex: String,
        action: Int,
    ): Int = withContext(Dispatchers.IO) {
        var status = 0
        val data = httpsPinnedRequest(
            host = host, httpsPort = httpsPort, expectedCertSha256Hex = expectedCertSha256Hex,
            method = "POST", path = "aurora-session-privacy", uniqueId = "",
            query = "action=${AuroraNative.privacyAction(action)}", includeUniqueId = false,
            privacyResponse = { code, _, _ -> status = code },
        )
        AuroraNative.privacyHttpMode(status, data, action == PrivacySession.STATUS)
    }

    internal suspend fun saveAuroraPrivacyAppearance(
        host: String,
        httpsPort: Int,
        expectedCertSha256Hex: String,
        style: PrivacyStyle,
        lastDigest: String?,
    ): Int = withContext(Dispatchers.IO) {
        suspend fun post(query: String, image: PrivacyStyle.Image? = null): Pair<Int, Int> {
            ensureActive()
            var status = 0
            var receipt = 0
            httpsPinnedRequest(
                host = host, httpsPort = httpsPort, expectedCertSha256Hex = expectedCertSha256Hex,
                method = "POST", path = "aurora-privacy-appearance", uniqueId = "",
                query = query, includeUniqueId = false, timeoutMs = 10_000,
                body = image?.png, privacyDigest = image?.digest,
                contentType = if (image != null) "image/png" else null,
                privacyResponse = { code, length, apply ->
                    status = code
                    receipt = AuroraNative.privacyHttpSave(code, length, apply?.toByteArray())
                },
            )
            return status to receipt
        }
        when (style) {
            is PrivacyStyle.Preset -> post(requireNotNull(AuroraNative.privacyStyleQuery(style.name, null))).second
            is PrivacyStyle.Image -> {
                if (lastDigest == style.digest) {
                    val cached = post(requireNotNull(AuroraNative.privacyStyleQuery(null, style.digest)))
                    if (cached.first != 409) return@withContext cached.second
                }
                post("action=" + AuroraNative.privacyAppearanceAction(false), style).second
            }
        }
    }

    internal suspend fun postBitrate(
        identity: AuroraIdentityStore.ClientIdentity,
        host: String,
        httpsPort: Int,
        expectedCertSha256Hex: String,
        query: String,
    ): ByteArray? = withContext(Dispatchers.IO) {
        ensureActive()
        httpsPinnedRequest(
            host = host,
            httpsPort = httpsPort,
            expectedCertSha256Hex = expectedCertSha256Hex,
            method = "POST",
            path = "aurora-video-bitrate-v2",
            query = query,
            uniqueId = "",
            includeUniqueId = false,
            boundIdentity = identity,
            responseLimit = 16 * 1024,
        )
    }

    suspend fun launchOrResumeApp(
        host: String,
        httpsPort: Int = AuroraNative.GAMESTREAM_HTTPS_PORT,
        expectedCertSha256Hex: String,
        appId: Int,
        width: Int,
        height: Int,
        fps: Int,
        hdrEnabled: Boolean = false,
        yuv444Enabled: Boolean = false,
        surround51: Boolean = false,
        muteHostSpeakers: Boolean = true,
        resume: Boolean = false,
        safetySessionId: String? = null,
        launchTls: LaunchTls? = null,
        rtspBatchAdvertised: Boolean = false,
    ): StreamLaunchResult? = withContext(Dispatchers.IO) {
        runCatching {
            require(appId > 0 && width > 0 && height > 0 && fps > 0)
            val riKey16 = ByteArray(16).also { random.nextBytes(it) }
            val riKeyId = random.nextInt()
            val riIv16 = ByteBuffer.allocate(16).order(ByteOrder.BIG_ENDIAN).putInt(riKeyId).array()
            val fields = requireNotNull(AuroraNative.launchFields(width, height, fps, hdrEnabled, yuv444Enabled,
                muteHostSpeakers, surround51))
            val query = "appid=$appId$fields" +
                "&rikey=${riKey16.toHexLower()}&rikeyid=$riKeyId" +
                safetySessionId?.let(SafetyWire::launchField).orEmpty() +
                launchExtensions(AuroraNative.getLaunchQueryParams(), rtspBatchAdvertised)
            // A handoff has no initial probe pool. It must still carry the actual
            // HTTPS egress choice into the new media session, including fallback.
            val tls = launchTls ?: LaunchTls(identityStore.loadOrCreate(), expectedCertSha256Hex)
            val root = try {
                sunshineRequest(host, httpsPort, expectedCertSha256Hex,
                    if (resume) "resume" else "launch", query, timeoutMs = 30_000, launchTls = tls)
            } finally {
                if (launchTls == null) tls.close()
            } ?: return@runCatching null
            if (root.tagName != "root" || root.getAttribute("xmlns").isNotEmpty()) return@runCatching null
            val children = ArrayList<String>()
            val nodes = root.childNodes
            for (i in 0 until nodes.length) {
                val child = nodes.item(i) as? Element ?: continue
                if (child.getAttribute("xmlns").isNotEmpty() || child.getElementsByTagName("*").length != 0)
                    return@runCatching null
                children.add(child.tagName)
                children.add(child.textContent)
            }
            val sessionUrl = AuroraNative.launchUrl(root.getAttribute("status_code"), resume, children.toTypedArray())
                ?: return@runCatching null
            StreamLaunchResult(sessionUrl, riKey16, riKeyId, riIv16, safetySessionId, tls.mediaPath)
        }.onFailure { TraceLog.fault("stream", "launchResult", it) }.getOrNull().also {
            TraceLog.event("stream", "launchResult", "peer" to TraceLog.peer(host),
                "resume" to resume, "ok" to (it != null))
        }
    }

    suspend fun quitRemoteApp(
        host: String,
        httpsPort: Int = AuroraNative.GAMESTREAM_HTTPS_PORT,
        expectedCertSha256Hex: String,
    ): Boolean = withContext(Dispatchers.IO) {
        runCatching { sunshineRequest(host, httpsPort, expectedCertSha256Hex, "cancel")?.tagText("cancel") == "1" }.getOrDefault(false)
    }

    private suspend fun sunshineRequest(
        host: String,
        port: Int,
        pin: String,
        path: String,
        query: String = "",
        timeoutMs: Int = 6000,
        launchTls: LaunchTls? = null,
    ): Element? {
        val bytes = httpsPinnedRequest(host, port, pin, "GET", path, query, timeoutMs = timeoutMs, launchTls = launchTls) ?: return null
        val xml = bytes.toString(Charsets.UTF_8)
        if (xml.contains("<!DOCTYPE")) return null
        val builder = DocumentBuilderFactory.newInstance().newDocumentBuilder()
        builder.setEntityResolver { _, _ -> InputSource(StringReader("")) }
        val root = builder.parse(InputSource(StringReader(xml))).documentElement
        val status = root.getAttribute("status_code")
        connectionOperation(path)?.let {
            TraceLog.event("stream", "protocolStatus", "op" to it, "peer" to TraceLog.peer(host),
                "status" to (status.toIntOrNull() ?: -1))
        }
        return root.takeIf { status.isEmpty() || status == "200" }
    }

    private fun Element.tagText(tag: String): String? = getElementsByTagName(tag).item(0)?.textContent?.trim()

    private fun httpGetPlain(
        host: String,
        port: Int,
        path: String,
        query: String,
        readTimeoutMs: Int = 5000,
        uniqueId: String = clientUniqueIdHex(),
        cancelJob: Job? = null,
    ): String? = runCatching {
        val formattedHost = if (host.contains(':') && !host.startsWith("[")) "[$host]" else host
        val fullQuery = if (query.isEmpty()) {
            "uniqueid=$uniqueId&uuid=${UUID.randomUUID()}"
        } else {
            "$query&uniqueid=$uniqueId&uuid=${UUID.randomUUID()}"
        }
        val url = URL("http://$formattedHost:$port/$path?$fullQuery")
        val conn = (url.openConnection() as HttpURLConnection).apply {
            connectTimeout = 5000
            readTimeout = readTimeoutMs
            requestMethod = "GET"
        }
        val cancelHandle = cancelJob?.invokeOnCompletion { cause ->
            if (cause != null) {
                Thread { runCatching { conn.disconnect() } }.start()
            }
        }
        try {
            if (conn.responseCode !in 200..299) return null
            conn.inputStream.bufferedReader(Charsets.UTF_8).use { it.readText() }
        } finally {
            cancelHandle?.dispose()
            conn.disconnect()
        }
    }.getOrNull()

    private fun clientUniqueIdHex(identity: AuroraIdentityStore.ClientIdentity = identityStore.loadOrCreate()): String =
        identity.certificateSha256.take(8).joinToString("") { "%02X".format(it) }

    private suspend fun httpsPinnedRequest(
        host: String,
        httpsPort: Int,
        expectedCertSha256Hex: String,
        method: String,
        path: String,
        query: String,
        body: ByteArray? = null,
        contentType: String? = null,
        timeoutMs: Int = 6000,
        uniqueId: String = clientUniqueIdHex(),
        includeUniqueId: Boolean = true,
        privacyResponse: ((Int, Int, String?) -> Unit)? = null,
        privacyDigest: String? = null,
        boundIdentity: AuroraIdentityStore.ClientIdentity? = null,
        responseLimit: Int? = null,
        onPinMismatch: (() -> Unit)? = null,
        launchTls: LaunchTls? = null,
        onUnauthorized: (() -> Unit)? = null,
        streamProbe: Boolean = false,
    ): ByteArray? = runCatching {
        val identity = boundIdentity ?: identityStore.loadOrCreate()
        val operation = connectionOperation(path)
        val started = TraceLog.now()
        if (operation != null) TraceLog.event("https", "request", "op" to operation,
            "peer" to TraceLog.peer(host), "port" to httpsPort, "timeoutMs" to timeoutMs)
        val formattedHost = if (host.contains(':') && !host.startsWith("[")) "[$host]" else host
        val fullQuery = when {
            !includeUniqueId -> query
            query.isEmpty() -> "uniqueid=$uniqueId&uuid=${UUID.randomUUID()}"
            else -> "$query&uniqueid=$uniqueId&uuid=${UUID.randomUUID()}"
        }
        val url = if (fullQuery.isEmpty()) {
            URL("https://$formattedHost:$httpsPort/$path")
        } else {
            URL("https://$formattedHost:$httpsPort/$path?$fullQuery")
        }
        if (launchTls != null) {
            require(method == "GET" && path in setOf("serverinfo", "launch", "resume"))
            return launchTls.get(identity, expectedCertSha256Hex, url, timeoutMs,
                responseLimit ?: 1024 * 1024, onUnauthorized)
        }
        val sslContext = createPinnedMutualTlsContext(identity, expectedCertSha256Hex, onPinMismatch) {
            if (operation != null) TraceLog.event("https", "server_verified", "op" to operation,
                "port" to httpsPort, "ms" to (TraceLog.now() - started))
        }
        val streamRequest = when (path) {
            "serverinfo" -> streamProbe
            "launch", "resume", "cancel", "aurora-session-privacy",
            "aurora-privacy-appearance", "aurora-video-bitrate-v2" -> true
            else -> false
        }
        val connection = if (streamRequest) DirectSockets.open(url, java.net.Proxy.NO_PROXY)
            else url.openConnection(java.net.Proxy.NO_PROXY)
        val conn = (connection as HttpsURLConnection).apply {
            setRequestProperty("Connection", "close")
            sslSocketFactory = sslContext.socketFactory
            instanceFollowRedirects = false
            useCaches = false
            setHostnameVerifier { _, _ -> true } // Verified strictly via SHA-256 leaf cert pinning in TrustManager
            connectTimeout = minOf(timeoutMs, 5000)
            readTimeout = timeoutMs
            requestMethod = method
            if (privacyDigest != null) setRequestProperty("X-Aurora-Privacy-Sha256", privacyDigest)
            if (contentType != null) {
                setRequestProperty("Content-Type", contentType)
            }
            if (method == "POST") {
                doOutput = true
                val payload = body ?: ByteArray(0)
                setFixedLengthStreamingMode(payload.size)
                outputStream.use { it.write(payload) }
            }
        }
        try {
            if (operation != null && method == "GET") {
                TraceLog.event("https", "connect_begin", "op" to operation, "port" to httpsPort)
                conn.connect()
                TraceLog.event("https", "connected", "port" to httpsPort, "op" to operation, "ms" to (TraceLog.now() - started))
            }
            val code = conn.responseCode
            if (operation != null) TraceLog.event("https", "response", "op" to operation,
                "peer" to TraceLog.peer(host), "status" to code, "ms" to (TraceLog.now() - started))
            if (responseLimit != null) {
                if (code == 204 && path == "aurora-wallpaper") return ByteArray(0)
                if (code != 200 || conn.contentLength > responseLimit) return null
                if (path == "aurora-wallpaper" &&
                    !conn.contentType?.substringBefore(';')?.trim().equals("image/jpeg", true)) return null
                val declared = conn.contentLength
                return conn.inputStream.use { it.readCoverBounded(responseLimit) }
                    ?.takeIf { declared < 0 || it.size == declared }
            }
            privacyResponse?.invoke(code, conn.contentLength.coerceAtLeast(0),
                conn.getHeaderField("X-Aurora-Privacy-Apply"))
            if (privacyResponse != null && code != 200) return null
            if (privacyResponse != null) {
                return conn.inputStream.use { input ->
                    val bytes = ByteArray(16)
                    var count = 0
                    while (count < bytes.size) {
                        val n = input.read(bytes, count, bytes.size - count)
                        if (n <= 0) break
                        count += n
                    }
                    bytes.copyOf(count)
                }
            }
            if (code == 204) return ByteArray(0)
            if (code !in 200..299) return null
            conn.inputStream.use { it.readBytes() }
        } finally {
            conn.disconnect()
        }
    }.onFailure { error ->
        if (error is kotlinx.coroutines.CancellationException) throw error
        connectionOperation(path)?.let {
            TraceLog.event("https", "failed", "op" to it, "port" to httpsPort,
                "timeout" to (error is java.net.SocketTimeoutException))
            TraceLog.fault("https", it, error)
        }
    }.getOrNull()

    private fun connectionOperation(path: String): String? = when (path) {
        "serverinfo" -> "probe"
        "aurora-wallpaper" -> "cover"
        "launch" -> "start"
        "resume" -> "rejoin"
        "aurora-session-privacy" -> "privacy"
        "aurora-privacy-appearance" -> "appearance"
        "aurora-video-bitrate-v2" -> "bitrate"
        "aurora-power" -> "power"
        else -> null
    }

    companion object {
        // Keep the core's existing offer for legacy hosts. Add it only when an
        // advertising host is paired with a core that omitted the query field.
        internal fun launchExtensions(core: String, advertised: Boolean): String =
            if (advertised && core.split('&').none { it.substringBefore('=') == "auroraBatch" })
                "$core&auroraBatch=1" else core

        internal fun parseServerInfoXml(raw: ByteArray, http: Int, https: Int, rtt: Int,
                                        onUnauthorized: (() -> Unit)? = null): ServerInfoSnapshot? {
            if (raw.size > AuroraNative.serverInfoLimit()) return null
            val names = AuroraNative.serverInfoFields()
            val fields = arrayOfNulls<String>(names.size)
            try {
                val xml = raw.decodeToString(throwOnInvalidSequence = true)
                if ("<!DOCTYPE" in xml) return null
                val builder = DocumentBuilderFactory.newInstance().apply { isNamespaceAware = true }
                    .newDocumentBuilder()
                builder.setEntityResolver { _, _ -> InputSource(StringReader("")) }
                val root = builder.parse(InputSource(StringReader(xml.removePrefix("\uFEFF")))).documentElement
                if (root.nodeName != "root" || !root.namespaceURI.isNullOrEmpty()) return null
                when (root.getAttribute("status_code")) {
                    "401" -> { onUnauthorized?.invoke(); return null }
                    "200" -> Unit
                    else -> return null
                }
                val children = root.childNodes
                for (i in 0 until children.length) {
                    val node = children.item(i)
                    if (node !is org.w3c.dom.Element || !node.namespaceURI.isNullOrEmpty()) continue
                    val index = names.indexOf(node.nodeName)
                    if (index < 0) continue
                    if (fields[index] != null || node.getElementsByTagName("*").length != 0) return null
                    fields[index] = node.textContent
                }
            } catch (_: Exception) {
                return null
            }
            if (onUnauthorized != null && fields[names.indexOf("PairStatus")] !in listOf("0", "1")) return null
            val n = IntArray(14)
            val text = AuroraNative.normalizeServerInfo(fields, http, https, n) ?: return null
            return ServerInfoSnapshot(
                uniqueId = text[0]!!, hostname = text[1]!!, appVersion = text[2]!!,
                paired = n[0] != 0, encoderProbing = n[1] != 0, supportsPower = n[2] != 0,
                supportsSessionPrivacy = n[3] != 0, privacyDisplayOff = n[4] != 0,
                supportsSessionDisplays = n[5] != 0, displayWidth = n[6], displayHeight = n[7],
                rttMs = rtt, httpPort = n[8], httpsPort = n[9], gfeVersion = text[3]!!,
                serverCodecModeSupport = n[10], currentGame = n[11], macAddress = text[4],
                // An HTTP discovery reply can claim PairStatus=1. Only the pinned
                // caller supplies a nonzero HTTPS port before normalization.
                desktopAppId = if (https > 0 && n[0] == 1) n[12] else 0,
                rtspBatch = https > 0 && n[0] == 1 && n[13] == 1,
            )
        }

        internal fun isCertificatePin(value: String?): Boolean = value != null && AuroraNative.certificatePin(value) != null

        // HTTPS and companion RPC share the paired identity and the exact same DER leaf pin.
        internal fun createPinnedMutualTlsContext(
            identity: AuroraIdentityStore.ClientIdentity,
            expectedServerSha256Hex: String,
            onPinMismatch: (() -> Unit)? = null,
            onServerVerified: (() -> Unit)? = null,
        ): SSLContext = createPinnedMutualTlsContext(identity, requireNotNull(AuroraNative.certificatePin(expectedServerSha256Hex)) {
            "Invalid host certificate pin"
        }, onPinMismatch, onServerVerified)

        internal fun createPinnedMutualTlsContext(
            identity: AuroraIdentityStore.ClientIdentity,
            digest: ByteArray,
            onPinMismatch: (() -> Unit)? = null,
            onServerVerified: (() -> Unit)? = null,
        ): SSLContext = pinnedTls(identity, digest, onPinMismatch, onServerVerified).context

        internal data class PinnedTls(val context: SSLContext, val trust: X509TrustManager)

        internal fun pinnedTls(
            identity: AuroraIdentityStore.ClientIdentity,
            digest: ByteArray,
            onPinMismatch: (() -> Unit)? = null,
            onServerVerified: (() -> Unit)? = null,
        ): PinnedTls {
            require(digest.size == 32)
            val expectedBytes = digest.copyOf()
            identity.certificate.checkValidity()
            val ks = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
                load(null, null)
                setKeyEntry("client", identity.privateKey, charArrayOf(), arrayOf(identity.certificate))
            }
            val kmf = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm()).apply {
                init(ks, charArrayOf())
            }
            val pinTm = object : X509TrustManager {
                override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?) {
                    throw CertificateException("Client-only TLS context")
                }
                override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?) {
                    if (chain.isNullOrEmpty()) throw CertificateException("Missing server certificate")
                    val actual = MessageDigest.getInstance("SHA-256").digest(chain[0].encoded)
                    if (!MessageDigest.isEqual(actual, expectedBytes)) {
                        onPinMismatch?.invoke()
                        throw CertificateException("Host TLS certificate does not match pinned Tailscale digest")
                    }
                    chain[0].checkValidity()
                    onServerVerified?.invoke()
                }
                override fun getAcceptedIssuers(): Array<X509Certificate> = emptyArray()
            }
            return PinnedTls(SSLContext.getInstance("TLS").apply {
                init(kmf.keyManagers, arrayOf<TrustManager>(pinTm), null)
            }, pinTm)
        }

        fun extractXmlTag(xml: String, tag: String): String? {
            val open = "<$tag>"
            val close = "</$tag>"
            val start = xml.indexOf(open)
            if (start < 0) return null
            val contentStart = start + open.length
            val end = xml.indexOf(close, contentStart)
            if (end < 0) return null
            return xml.substring(contentStart, end).trim()
        }

        fun ByteArray.toHexLower(): String = joinToString("") { "%02x".format(it) }

        fun String.hexToBytes(): ByteArray {
            val clean = trim()
            require(clean.length % 2 == 0)
            return ByteArray(clean.length / 2) { i ->
                clean.substring(i * 2, i * 2 + 2).toInt(16).toByte()
            }
        }
    }
}
