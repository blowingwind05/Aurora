// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.AuroraNative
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
import javax.crypto.Cipher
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

private fun InputStream.readCoverBounded(limit: Int): ByteArray? {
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
    var revision = ""
        private set

    fun read(): T? = runCatching {
        val limit = AuroraNative.wallpaperLimits[0]
        if (!Files.isRegularFile(file.toPath(), LinkOption.NOFOLLOW_LINKS) || file.length() !in 1L..limit.toLong())
            return null
        val bytes = file.inputStream().use { it.readCoverBounded(limit) } ?: return null
        decode(bytes)?.also { revision = digest(bytes) }
    }.getOrNull()

    // null = unavailable (try next route), empty = HTTP 204 (stop).
    suspend fun refresh(routes: List<suspend (String) -> ByteArray?>): T? {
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
            if (bytes.isEmpty()) return null
            if (bytes.size > AuroraNative.wallpaperLimits[0]) continue
            val nextRevision = digest(bytes)
            if (nextRevision == revision) return null
            val image = decode(bytes) ?: continue
            val parent = file.parentFile ?: return null
            parent.mkdirs()
            val temp = File.createTempFile("cover-", ".tmp", parent)
            try {
                temp.writeBytes(bytes)
                currentCoroutineContext().ensureActive()
                Files.move(temp.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
                revision = nextRevision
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
    )

    data class RemoteSunshineApp(val id: Int, val title: String, val isHdrSupported: Boolean, val isDesktop: Boolean)

    data class StreamLaunchResult(
        val sessionUrl0: String, val riKey16: ByteArray, val riKeyId: Int, val riIv16: ByteArray,
        // Sunshine does not echo the ID. Only the subsequent paired status POST confirms ownership.
        val safetySessionId: String? = null,
    )

    data class GrantExchangeResult(
        val accepted: Boolean,
        val hostCertSha256Hex: String,
        val publicIpv6Candidates: List<String>,
        val terminal: Boolean = false,
    )

    suspend fun scanLanPresence(timeoutMs: Int = 900): List<LanPresenceHit> = withContext(Dispatchers.IO) {
        val identity = identityStore.loadOrCreate()
        val nonce = ByteArray(16).also { random.nextBytes(it) }
        val requestPkt = AuroraNative.encodePresenceRequest(nonce)

        scanLanReplies(requestPkt, timeoutMs) { source, packet ->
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
            onPinMismatch = onPinMismatch,
        ) ?: return@withContext null
        val rttMs = ((System.nanoTime() - startNs) / 1_000_000L).toInt().coerceAtLeast(1)
        parseServerInfoXml(raw, httpPortFallback, httpsPort, rttMs)
    }

    private fun probeSinglePort(
        host: String,
        httpPort: Int,
        timeoutMs: Int,
    ): ServerInfoSnapshot? = runCatching {
        val startNs = System.nanoTime()
        val formattedHost = if (host.contains(':') && !host.startsWith("[")) "[$host]" else host
        val url = URL("http://$formattedHost:$httpPort/serverinfo")
        val conn = (url.openConnection() as HttpURLConnection).apply {
            connectTimeout = timeoutMs
            readTimeout = timeoutMs
            requestMethod = "GET"
            setRequestProperty("Accept-Encoding", "identity")
            setRequestProperty("Connection", "close")
        }
        val status = conn.responseCode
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
        parseServerInfoXml(raw, httpPort, 0, rttMs)
    }.getOrNull()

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

    /**
     * GameStream 5-stage SHA-256 + AES-128-ECB pairing with strict server certificate pinning.
     */
    suspend fun pairGameStream(
        host: String,
        httpPort: Int,
        httpsPort: Int,
        pin4: String,
        deviceName: String = "Aurora-${Build.MODEL.orEmpty().replace(" ", "-").ifEmpty { "Android" }}",
    ): String? = withContext(Dispatchers.IO) {
        // Fresh 16-hex session uniqueid prevents HTTP 409 ALREADY_EXISTS collisions on Sunshine
        val sessionUniqueId = ByteArray(8).also { random.nextBytes(it) }
            .joinToString("") { "%02X".format(it) }
        val job = currentCoroutineContext()[Job]
        var completed = false
        try {
            val identity = identityStore.loadOrCreate()
            val salt = ByteArray(16).also { random.nextBytes(it) }
            val saltedPin = salt + pin4.toByteArray(Charsets.US_ASCII)
            val aesKey = MessageDigest.getInstance("SHA-256").digest(saltedPin).copyOf(16)

            val certHex = identity.certificatePem.toHexLower()
            val safeDevName = java.net.URLEncoder.encode(deviceName, "UTF-8")
            val stage1 = httpGetPlain(
                host = host,
                port = httpPort,
                path = "pair",
                query = "devicename=$safeDevName&updateState=1&phrase=getservercert&salt=${salt.toHexLower()}&clientcert=$certHex",
                readTimeoutMs = 180_000,
                uniqueId = sessionUniqueId,
                cancelJob = job,
            ) ?: return@withContext null
            if (extractXmlTag(stage1, "paired") != "1") {
                Log.w("AuroraPair", "Stage 1 failed: $stage1")
                return@withContext null
            }
            val plainCertHex = extractXmlTag(stage1, "plaincert") ?: return@withContext null
            val serverCertPem = plainCertHex.hexToBytes()
            val cf = CertificateFactory.getInstance("X.509")
            val serverCert = cf.generateCertificate(serverCertPem.inputStream()) as X509Certificate
            val serverCertSha256Hex = MessageDigest.getInstance("SHA-256").digest(serverCert.encoded).toHexLower()

            val randomChallenge = ByteArray(16).also { random.nextBytes(it) }
            val encChallenge = aes128EcbEncrypt(randomChallenge, aesKey)
            val stage2 = httpGetPlain(
                host = host,
                port = httpPort,
                path = "pair",
                query = "devicename=roth&updateState=1&clientchallenge=${encChallenge.toHexLower()}",
                uniqueId = sessionUniqueId,
            ) ?: return@withContext null
            if (extractXmlTag(stage2, "paired") != "1") {
                Log.w("AuroraPair", "Stage 2 failed: $stage2")
                return@withContext null
            }

            val challengeRespDec = aes128EcbDecrypt(
                (extractXmlTag(stage2, "challengeresponse") ?: return@withContext null).hexToBytes(),
                aesKey,
            )
            val serverResponseHash = challengeRespDec.copyOfRange(0, 32)
            val serverChallenge16 = challengeRespDec.copyOfRange(32, 48)
            val clientSecret16 = ByteArray(16).also { random.nextBytes(it) }

            val clientSigBytes = identity.certificate.signature
            val respConcat = serverChallenge16 + clientSigBytes + clientSecret16
            val respHash = MessageDigest.getInstance("SHA-256").digest(respConcat)
            val encRespHash = aes128EcbEncrypt(respHash, aesKey)

            val stage3 = httpGetPlain(
                host = host,
                port = httpPort,
                path = "pair",
                query = "devicename=roth&updateState=1&serverchallengeresp=${encRespHash.toHexLower()}",
                uniqueId = sessionUniqueId,
            ) ?: return@withContext null
            if (extractXmlTag(stage3, "paired") != "1") {
                Log.w("AuroraPair", "Stage 3 failed: $stage3")
                return@withContext null
            }

            val pairingSecret = (extractXmlTag(stage3, "pairingsecret") ?: return@withContext null).hexToBytes()
            val serverSecret16 = pairingSecret.copyOfRange(0, 16)
            val serverSig = pairingSecret.copyOfRange(16, pairingSecret.size)

            val verifier = Signature.getInstance("SHA256withRSA")
            verifier.initVerify(serverCert.publicKey)
            verifier.update(serverSecret16)
            if (!verifier.verify(serverSig)) {
                Log.w("AuroraPair", "Server secret RSA signature verification failed")
                return@withContext null
            }

            val expectedServerHash = MessageDigest.getInstance("SHA-256")
                .digest(randomChallenge + serverCert.signature + serverSecret16)
            if (!expectedServerHash.contentEquals(serverResponseHash)) {
                Log.w("AuroraPair", "PIN hash mismatch at Stage 3")
                return@withContext null
            }

            val clientSecretSig = identityStore.signSha256Rsa(clientSecret16)
            val clientPairingSecret = (clientSecret16 + clientSecretSig).toHexLower()
            val stage4 = httpGetPlain(
                host = host,
                port = httpPort,
                path = "pair",
                query = "devicename=roth&updateState=1&clientpairingsecret=$clientPairingSecret",
                uniqueId = sessionUniqueId,
            ) ?: return@withContext null
            if (extractXmlTag(stage4, "paired") != "1") {
                Log.w("AuroraPair", "Stage 4 failed: $stage4")
                return@withContext null
            }

            val stage5 = httpsPinnedRequest(
                host = host,
                httpsPort = httpsPort,
                expectedCertSha256Hex = serverCertSha256Hex,
                method = "GET",
                path = "pair",
                query = "devicename=roth&updateState=1&phrase=pairchallenge",
                uniqueId = sessionUniqueId,
            )?.toString(Charsets.UTF_8) ?: return@withContext null
            if (extractXmlTag(stage5, "paired") != "1") {
                Log.w("AuroraPair", "Stage 5 failed: $stage5")
                return@withContext null
            }

            completed = true
            serverCertSha256Hex
        } catch (t: Throwable) {
            Log.w("AuroraPair", "Pairing aborted: ${t.message}")
            null
        } finally {
            if (!completed) {
                withContext(NonCancellable) {
                    // Triggers `fail_pair` -> `map_id_sess.erase` in Sunshine `nvhttp.cpp` so cancelled
                    // sessions immediately disappear from PC Aurora's `Moonlight 配对请求` dropdown!
                    httpGetPlain(
                        host = host,
                        port = httpPort,
                        path = "pair",
                        query = "phrase=cancel",
                        readTimeoutMs = 1500,
                        uniqueId = sessionUniqueId,
                    )
                }
            }
        }
    }

    suspend fun fetchAuroraWallpaper(
        host: String,
        httpsPort: Int,
        expectedCertSha256Hex: String,
        serverUuid: String,
        cachedRevisionSha256: String = "",
    ): ByteArray? = withContext(Dispatchers.IO) {
        if (serverUuid.isBlank() || !isCertificatePin(expectedCertSha256Hex)) return@withContext null
        val identity = runCatching { identityStore.loadExisting() }.getOrNull() ?: return@withContext null
        val query = AuroraNative.wallpaperQuery(cachedRevisionSha256) ?: return@withContext null
        val limits = AuroraNative.wallpaperLimits
        fun get(path: String, args: String, limit: Int) = httpsPinnedRequest(
            host, httpsPort, expectedCertSha256Hex, "GET", path, args,
            timeoutMs = limits[3], boundIdentity = identity, responseLimit = limit,
            uniqueId = identity.certificateSha256.take(8).joinToString("") { "%02X".format(it) },
        )
        val raw = get("serverinfo", "", AuroraNative.serverInfoLimit()) ?: return@withContext null
        val info = parseServerInfoXml(raw, AuroraNative.GAMESTREAM_HTTP_PORT, httpsPort, 0)
        if (info?.paired != true || !info.uniqueId.equals(serverUuid, true)) return@withContext null
        ensureActive()
        get("aurora-wallpaper", query, limits[0])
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

    suspend fun saveAuroraPrivacyAppearance(
        host: String,
        httpsPort: Int,
        expectedCertSha256Hex: String,
        pngBytes: ByteArray?,
    ): Int = withContext(Dispatchers.IO) {
        var receipt = 0
        val action = AuroraNative.privacyAppearanceAction(pngBytes == null)
        httpsPinnedRequest(
            host = host,
            httpsPort = httpsPort,
            expectedCertSha256Hex = expectedCertSha256Hex,
            method = "POST",
            path = "aurora-privacy-appearance", uniqueId = "",
            query = "action=$action",
            body = pngBytes,
            contentType = if (pngBytes != null) "image/png" else null,
            timeoutMs = 10_000,
            includeUniqueId = false,
            privacyResponse = { code, length, apply ->
                receipt = AuroraNative.privacyHttpSave(code, length, apply?.toByteArray())
            },
        )
        receipt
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

    suspend fun queryAppList(
        host: String,
        httpsPort: Int = AuroraNative.GAMESTREAM_HTTPS_PORT,
        expectedCertSha256Hex: String,
    ): List<RemoteSunshineApp>? = withContext(Dispatchers.IO) {
        runCatching {
            val root = sunshineRequest(host, httpsPort, expectedCertSha256Hex, "applist") ?: return@runCatching null
            val apps = root.getElementsByTagName("App")
            (0 until apps.length).map { index ->
                val app = apps.item(index) as Element
                val id = requireNotNull(app.tagText("ID")?.toIntOrNull())
                val title = requireNotNull(app.tagText("AppTitle"))
                RemoteSunshineApp(id, title, app.tagText("IsHdrSupported") in listOf("1", "true"), title.equals("Desktop", ignoreCase = true))
            }
        }.getOrNull()
    }

    suspend fun launchOrResumeApp(
        host: String,
        httpsPort: Int = AuroraNative.GAMESTREAM_HTTPS_PORT,
        expectedCertSha256Hex: String,
        appId: Int = 0,
        width: Int,
        height: Int,
        fps: Int,
        hdrEnabled: Boolean = false,
        yuv444Enabled: Boolean = false,
        surround51: Boolean = false,
        muteHostSpeakers: Boolean = true,
        resume: Boolean = false,
        safetySessionId: String? = null,
    ): StreamLaunchResult? = withContext(Dispatchers.IO) {
        runCatching {
            require(width > 0 && height > 0 && fps > 0)
            var resolvedAppId = appId
            if (resolvedAppId <= 0) {
                val remoteApps = queryAppList(host, httpsPort, expectedCertSha256Hex).orEmpty()
                resolvedAppId = (remoteApps.firstOrNull { it.isDesktop } ?: remoteApps.firstOrNull())?.id ?: 1
            }

            val riKey16 = ByteArray(16).also { random.nextBytes(it) }
            val riKeyId = random.nextInt()
            val riIv16 = ByteBuffer.allocate(16).order(ByteOrder.BIG_ENDIAN).putInt(riKeyId).array()
            val fields = requireNotNull(AuroraNative.launchFields(width, height, fps, hdrEnabled, yuv444Enabled,
                muteHostSpeakers, surround51))
            val query = "appid=$resolvedAppId$fields" +
                "&rikey=${riKey16.toHexLower()}&rikeyid=$riKeyId" +
                safetySessionId?.let(SafetyWire::launchField).orEmpty() +
                AuroraNative.getLaunchQueryParams()
            val root = sunshineRequest(
                host = host,
                port = httpsPort,
                pin = expectedCertSha256Hex,
                path = if (resume) "resume" else "launch",
                query = query,
                timeoutMs = 30_000,
            ) ?: return@runCatching null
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
            StreamLaunchResult(sessionUrl, riKey16, riKeyId, riIv16, safetySessionId)
        }.getOrNull()
    }

    suspend fun quitRemoteApp(
        host: String,
        httpsPort: Int = AuroraNative.GAMESTREAM_HTTPS_PORT,
        expectedCertSha256Hex: String,
    ): Boolean = withContext(Dispatchers.IO) {
        runCatching { sunshineRequest(host, httpsPort, expectedCertSha256Hex, "cancel")?.tagText("cancel") == "1" }.getOrDefault(false)
    }

    private fun sunshineRequest(
        host: String,
        port: Int,
        pin: String,
        path: String,
        query: String = "",
        timeoutMs: Int = 6000,
    ): Element? {
        val bytes = httpsPinnedRequest(host, port, pin, "GET", path, query, timeoutMs = timeoutMs) ?: return null
        val xml = bytes.toString(Charsets.UTF_8)
        if (xml.contains("<!DOCTYPE")) return null
        val builder = DocumentBuilderFactory.newInstance().newDocumentBuilder()
        builder.setEntityResolver { _, _ -> InputSource(StringReader("")) }
        val root = builder.parse(InputSource(StringReader(xml))).documentElement
        val status = root.getAttribute("status_code")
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

    private fun httpsPinnedRequest(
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
        boundIdentity: AuroraIdentityStore.ClientIdentity? = null,
        responseLimit: Int? = null,
        onPinMismatch: (() -> Unit)? = null,
    ): ByteArray? = runCatching {
        val identity = boundIdentity ?: identityStore.loadOrCreate()
        val sslContext = createPinnedMutualTlsContext(identity, expectedCertSha256Hex, onPinMismatch)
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
        val conn = (url.openConnection() as HttpsURLConnection).apply {
            sslSocketFactory = sslContext.socketFactory
            if (privacyResponse != null || responseLimit != null) instanceFollowRedirects = false
            if (responseLimit != null) useCaches = false
            setHostnameVerifier { _, _ -> true } // Verified strictly via SHA-256 leaf cert pinning in TrustManager
            connectTimeout = timeoutMs
            readTimeout = timeoutMs
            requestMethod = method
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
            val code = conn.responseCode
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
    }.getOrNull()

    private fun aes128EcbEncrypt(plain: ByteArray, key16: ByteArray): ByteArray {
        val cipher = Cipher.getInstance("AES/ECB/NoPadding")
        cipher.init(Cipher.ENCRYPT_MODE, SecretKeySpec(key16, "AES"))
        return cipher.doFinal(plain)
    }

    private fun aes128EcbDecrypt(cipherBytes: ByteArray, key16: ByteArray): ByteArray {
        val cipher = Cipher.getInstance("AES/ECB/NoPadding")
        cipher.init(Cipher.DECRYPT_MODE, SecretKeySpec(key16, "AES"))
        return cipher.doFinal(cipherBytes)
    }

    companion object {
        internal fun parseServerInfoXml(raw: ByteArray, http: Int, https: Int, rtt: Int): ServerInfoSnapshot? {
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
                if (root.nodeName != "root" || !root.namespaceURI.isNullOrEmpty() ||
                    root.getAttribute("status_code") != "200") return null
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
            val n = IntArray(12)
            val text = AuroraNative.normalizeServerInfo(fields, http, https, n) ?: return null
            return ServerInfoSnapshot(
                uniqueId = text[0]!!, hostname = text[1]!!, appVersion = text[2]!!,
                paired = n[0] != 0, encoderProbing = n[1] != 0, supportsPower = n[2] != 0,
                supportsSessionPrivacy = n[3] != 0, privacyDisplayOff = n[4] != 0,
                supportsSessionDisplays = n[5] != 0, displayWidth = n[6], displayHeight = n[7],
                rttMs = rtt, httpPort = n[8], httpsPort = n[9], gfeVersion = text[3]!!,
                serverCodecModeSupport = n[10], currentGame = n[11], macAddress = text[4],
            )
        }

        internal fun isCertificatePin(value: String?): Boolean = value != null && AuroraNative.certificatePin(value) != null

        // HTTPS and companion RPC share the paired identity and the exact same DER leaf pin.
        internal fun createPinnedMutualTlsContext(
            identity: AuroraIdentityStore.ClientIdentity,
            expectedServerSha256Hex: String,
            onPinMismatch: (() -> Unit)? = null,
        ): SSLContext = createPinnedMutualTlsContext(identity, requireNotNull(AuroraNative.certificatePin(expectedServerSha256Hex)) {
            "Invalid host certificate pin"
        }, onPinMismatch)

        internal fun createPinnedMutualTlsContext(
            identity: AuroraIdentityStore.ClientIdentity,
            digest: ByteArray,
            onPinMismatch: (() -> Unit)? = null,
        ): SSLContext {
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
                    chain[0].checkValidity()
                    val actual = MessageDigest.getInstance("SHA-256").digest(chain[0].encoded)
                    if (!MessageDigest.isEqual(actual, expectedBytes)) {
                        onPinMismatch?.invoke()
                        throw CertificateException("Host TLS certificate does not match pinned Tailscale digest")
                    }
                }
                override fun getAcceptedIssuers(): Array<X509Certificate> = emptyArray()
            }
            return SSLContext.getInstance("TLS").apply {
                init(kmf.keyManagers, arrayOf<TrustManager>(pinTm), null)
            }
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
