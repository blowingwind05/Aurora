// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
@testable import AuroraMobileKit
import XCTest

final class AuroraMobileTests: XCTestCase {

    private actor FeedLog {
        var started: Set<String> = []
        var cancelled: Set<String> = []

        func recordStart(_ endpoint: String) { started.insert(endpoint) }
        func recordCancellation(_ endpoint: String) { cancelled.insert(endpoint) }
    }

    func testUpdateRaceCancelsOtherSource() async {
        typealias Checker = AuroraUpdateChecker
        let endpoints: Set<String> = [Checker.latestReleaseURL, Checker.mirrorURL]
        for winner in endpoints {
            let log = FeedLog()
            let result = await Checker.preferred(timeout: 1) { endpoint in
                await log.recordStart(endpoint)
                if endpoint == winner {
                    // Neither source may need the other to fail before it starts.
                    while !Task.isCancelled {
                        let started = await log.started
                        if started == endpoints { break }
                        await Task.yield()
                    }
                    return Checker.Check(endpoint, valid: true)
                }
                do {
                    try await Task.sleep(for: .seconds(3))
                } catch {
                    await log.recordCancellation(endpoint)
                }
                return Checker.Check(Checker.networkError)
            }
            let cancelled = await log.cancelled
            XCTAssertEqual(result.message, winner)
            XCTAssertEqual(result.source, winner == Checker.mirrorURL ? .cnb : .github)
            XCTAssertEqual(cancelled, endpoints.subtracting([winner]))
        }
    }

    func testUpdateRaceDeadline() async {
        typealias Checker = AuroraUpdateChecker
        let log = FeedLog()
        let result = await Checker.preferred(timeout: 0.1) { endpoint in
            do {
                try await Task.sleep(for: .seconds(3))
            } catch {
                await log.recordCancellation(endpoint)
            }
            return Checker.Check(endpoint, valid: true)
        }
        let cancelled = await log.cancelled
        XCTAssertEqual(cancelled, [Checker.latestReleaseURL, Checker.mirrorURL])
        XCTAssertNil(result.source)
        XCTAssertEqual(result.message, Checker.networkError)
    }

    func testUpdateMirror() async throws {
        typealias Checker = AuroraUpdateChecker
        for winner in [Checker.latestReleaseURL, Checker.mirrorURL] {
            let result = await Checker.preferred { endpoint in
                guard endpoint == winner else { return Checker.Check(Checker.invalidJsonError) }
                try? await Task.sleep(for: .milliseconds(20))
                return Checker.Check(Checker.upToDate, valid: true)
            }
            XCTAssertEqual(result.message, Checker.upToDate)
        }
        let failed = await Checker.preferred { _ in Checker.Check(Checker.notFoundRelease) }
        XCTAssertEqual(failed.message, Checker.networkError)
        let cdn = try XCTUnwrap(URL(string: "https://asset.cnb.cool/assets/t/example"))
        XCTAssertTrue(Checker.allowed(cdn, mirror: true))
        XCTAssertFalse(Checker.allowed(cdn, mirror: false))
        for address in ["http://asset.cnb.cool", "https://asset.cnb.cool.evil.org",
                        "https://asset.cnb.cool:444", "https://user@asset.cnb.cool", "https://cnb.cool/other"] {
            XCTAssertFalse(Checker.allowed(try XCTUnwrap(URL(string: address)), mirror: true))
        }
    }

    func testPresenceRoundTripAndDotNetGuid() {
        let bridge = AuroraNativeBridge.shared
        let nonce = Data((1...16).map { UInt8($0) })
        guard let req = bridge.encodePresenceRequest(nonce16: nonce) else {
            XCTFail("Failed to encode presence request")
            return
        }
        XCTAssertEqual(req.count, 192)

        var hostInfo = aurora_presence_info_t()
        _ = "00112233-4455-6677-8899-aabbccddeeff".withCString {
            aurora_uuid_parse($0, &hostInfo.uuid_rfc4122.0)
        }
        hostInfo.platform = AURORA_PLATFORM_MACOS
        hostInfo.hosting = true
        "书房 Mac".withCString { src in
            withUnsafeMutablePointer(to: &hostInfo.name) { dst in
                dst.withMemoryRebound(to: CChar.self, capacity: 141) { ptr in
                    strncpy(ptr, src, 140)
                }
            }
        }

        let hint = "0123456789abcdef"
        withUnsafeMutableBytes(of: &hostInfo.wallpaper_revision) { bytes in
            bytes.copyBytes(from: Array(hint.utf8) + [0])
        }
        var reply = Data(count: 192)
        let ok = req.withUnsafeBytes { qBuf in
            reply.withUnsafeMutableBytes { rBuf in
                aurora_presence_encode_reply(
                    qBuf.bindMemory(to: UInt8.self).baseAddress,
                    &hostInfo,
                    rBuf.bindMemory(to: UInt8.self).baseAddress
                )
            }
        }
        XCTAssertTrue(ok)

        let decoded = bridge.decodePresenceReply(
            replyPacket: reply,
            requestPacket: req,
            localUuid: "11111111-2222-3333-4444-555555555555",
            fallbackAddress: "192.168.1.20"
        )
        XCTAssertEqual(decoded?.uuid, "00112233-4455-6677-8899-aabbccddeeff")
        XCTAssertEqual(decoded?.platform, "macOS")
        XCTAssertEqual(decoded?.hosting, true)
        XCTAssertEqual(decoded?.name, "书房 Mac")
        XCTAssertEqual(decoded?.wallpaperRevision, hint)
        XCTAssertEqual(decoded?.withoutWallpaper.wallpaperRevision, "")
    }

    func testDesktopViewportAndLocalPencilCoordinates() {
        let bridge = AuroraNativeBridge.shared
        let vp = bridge.computeViewport(stageSize: CGSize(width: 1001, height: 801),
                                        remoteWidth: 1920, remoteHeight: 1080)
        XCTAssertEqual(vp, CGRect(x: 0, y: 118, width: 1001, height: 564))
        let zoom = bridge.computeViewport(stageSize: CGSize(width: 1001, height: 800),
                                          remoteWidth: 1920, remoteHeight: 1080, zoomScale: 2,
                                          panOffset: CGSize(width: 9999, height: -9999))
        XCTAssertEqual(zoom, CGRect(x: 0, y: -328, width: 2002, height: 1128))
        let (u, v) = bridge.mapPointer(viewport: CGRect(origin: .zero, size: zoom.size),
                                       point: CGPoint(x: 500.5, y: 564))
        XCTAssertEqual(u, 0.25)
        XCTAssertEqual(v, 0.5)
    }

    func testViewportAndTouchpadBallistics() {
        let bridge = AuroraNativeBridge.shared
        let vp = bridge.computeViewport(stageSize: CGSize(width: 2400, height: 1080), remoteWidth: 1920, remoteHeight: 1080)
        XCTAssertEqual(vp.origin.x, 240, accuracy: 0.5)
        XCTAssertEqual(vp.size.width, 1920, accuracy: 0.5)

        let center = bridge.mapDirectTouch(viewport: vp, point: CGPoint(x: 1200, y: 540))
        XCTAssertTrue(center.inside)
        XCTAssertTrue((32766...32769).contains(center.normX))

        bridge.resetTouchpad()
        var sumDx: Int = 0
        for _ in 0..<10 {
            let step = bridge.stepTouchpad(deltaPt: CGSize(width: 0.25, height: 0), dtMs: 16, remoteWidth: 1920, stageWidthPt: 800)
            sumDx += Int(step.dx)
        }
        XCTAssertGreaterThanOrEqual(sumDx, 4)
    }

    func testWolMagicPacketAndVkWheelSprintLock() {
        let bridge = AuroraNativeBridge.shared
        let pkt = bridge.buildWolMagicPacket(macString: "D8:BB:C1:4A:82:19")
        XCTAssertNotNil(pkt)
        XCTAssertEqual(pkt?.count, 102)
        XCTAssertEqual(pkt?[0], 0xFF)
        XCTAssertEqual(pkt?[6], 0xD8)
        XCTAssertEqual(pkt?[11], 0x19)
        XCTAssertNil(bridge.buildWolMagicPacket(macString: "00:00:00:00:00:00"))

        XCTAssertEqual(bridge.resolveVkWheel(normDx: 0.04, normDy: -0.04), 0)
        XCTAssertEqual(bridge.resolveVkWheel(normDx: 0.0, normDy: -0.55), UInt8(AURORA_VK_WHEEL_W))
        let sprint = bridge.resolveVkWheel(normDx: 0.95, normDy: -0.95)
        XCTAssertNotEqual(sprint & UInt8(AURORA_VK_WHEEL_W), 0)
        XCTAssertNotEqual(sprint & UInt8(AURORA_VK_WHEEL_D), 0)
        XCTAssertNotEqual(sprint & UInt8(AURORA_VK_WHEEL_SPRINT), 0)
    }

    func testMoonlightCodecMasksOpusHeadAndVkPlanJson() {
        let bridge = AuroraNativeBridge.shared
        let mask = bridge.buildVideoFormatMask(codecPref: 0, hdr10: true, yuv444: true, hwAv1: true, hwHevc: true)
        XCTAssertNotEqual(mask & 0x8000, 0) // AV1_HIGH10_444
        XCTAssertNotEqual(mask & 0x0800, 0) // HEVC_REXT10_444

        let opusHead = bridge.buildOpusHead(sampleRate: 48000, channelCount: 2)
        XCTAssertEqual(opusHead.count, 19)
        XCTAssertEqual(String(data: opusHead.prefix(8), encoding: .ascii), "OpusHead")

        let presets = AuroraVkPlanRepository.loadBuiltInPresets()
        XCTAssertFalse(presets.isEmpty)
        let json = AuroraVkPlanRepository.exportPresetJSON(presets[0])
        let imported = AuroraVkPlanRepository.importPresetJSON(json)
        XCTAssertEqual(imported?.id, presets[0].id)
    }

    func testVisualSpecPresetsAndSidecarNavigation() {
        XCTAssertEqual(WallpaperChoice.builtInPresets.count, 8)
        XCTAssertEqual(BottomTab.active(for: .terminal), .devices)
        XCTAssertEqual(BottomTab.active(for: .portForward), .more)
        XCTAssertEqual(BottomTab.active(for: .fileHub), .devices)
        XCTAssertEqual(BottomTab.active(for: .more), .more)
        XCTAssertEqual(BottomTab.active(for: .about), .more)
        XCTAssertEqual(BottomTab.active(for: .accounts), .account)
    }

    func testUpdateCheckerVersionParsingAndReleaseMessages() {
        let current = AuroraUpdateChecker.parseVersion("0.8.0")
        XCTAssertNotNil(current)
        XCTAssertEqual(current?.displayString, "0.8.0")
        XCTAssertEqual(current?.userAgent, "Aurora/0.8.0.0")
        XCTAssertEqual(AuroraUpdateChecker.parseVersion("0.8.0.1")?.displayString, "0.8.0.1")
        XCTAssertNil(AuroraUpdateChecker.parseVersion(""))
        XCTAssertNil(AuroraUpdateChecker.parseVersion("8"))
        XCTAssertNil(AuroraUpdateChecker.parseVersion("0.8.0.0.0"))
        XCTAssertNil(AuroraUpdateChecker.parseVersion("0.8-alpha"))
        XCTAssertNil(AuroraUpdateChecker.parseVersion("2147483648.0"))
        XCTAssertNil(AuroraUpdateChecker.parseVersion("0.-8"))

        func release(_ tag: String) -> Data {
            Data("{\"draft\":false,\"prerelease\":false,\"tag_name\":\"\(tag)\"}".utf8)
        }

        let cases: [(Data, Int, String)] = [
            (release(" V0.8.0.1 "), 200, "发现新版本 0.8.0.1。"),
            (release("v0.8"), 200, AuroraUpdateChecker.upToDate),
            (release("\u{3000}V0.8\u{00a0}"), 200, AuroraUpdateChecker.upToDate),
            (release(""), 200, AuroraUpdateChecker.unrecognizedVersion),
            (Data(#"{"draft":"false","prerelease":false,"tag_name":"9.9"}"#.utf8), 200, AuroraUpdateChecker.noStableRelease),
            (Data(#"{"draft":true,"prerelease":false,"tag_name":"bad"}"#.utf8), 200, AuroraUpdateChecker.noStableRelease),
            (release("0.8.0.0"), 200, AuroraUpdateChecker.upToDate),
            (release("0.10"), 200, "发现新版本 0.10.0。"),
            (release("0.7.9.1"), 200, "当前版本高于已发布的正式版本 0.7.9.1。"),
            (release("v +0 . 08. -0"), 200, AuroraUpdateChecker.upToDate),
            (release("2147483648.0"), 200, AuroraUpdateChecker.unrecognizedVersion),
            (release("0.-8"), 200, AuroraUpdateChecker.unrecognizedVersion),
            (release("8"), 200, AuroraUpdateChecker.unrecognizedVersion),
            (release("0.8.0.0.0"), 200, AuroraUpdateChecker.unrecognizedVersion),
            (release("0.8-rc.1"), 200, AuroraUpdateChecker.unrecognizedVersion),
            (Data("{\"draft\":true,\"prerelease\":false,\"tag_name\":\"9.9\"}".utf8), 200, AuroraUpdateChecker.noStableRelease),
            (Data("{\"draft\":false,\"prerelease\":true,\"tag_name\":\"9.9\"}".utf8), 200, AuroraUpdateChecker.noStableRelease),
            (Data("{\"draft\":false,\"tag_name\":\"9.9\"}".utf8), 200, AuroraUpdateChecker.noStableRelease),
            (Data("{\"draft\":false,\"prerelease\":0,\"tag_name\":\"9.9\"}".utf8), 200, AuroraUpdateChecker.noStableRelease),
            (Data("{\"draft\":false,\"prerelease\":false,\"tag_name\":8}".utf8), 200, AuroraUpdateChecker.noStableRelease),
            (Data("true".utf8), 200, AuroraUpdateChecker.noStableRelease),
            (Data("{".utf8), 200, AuroraUpdateChecker.invalidJsonError),
            (Data(), 404, AuroraUpdateChecker.notFoundRelease),
            (Data(), 429, "无法检查更新。更新源返回 HTTP 429。"),
            (release("99.9"), 302, "无法检查更新。更新源返回 HTTP 302。"),
            (release("0.8"), 201, AuroraUpdateChecker.upToDate),
        ]

        for (body, status, expected) in cases {
            XCTAssertEqual(
                AuroraUpdateChecker.evaluateHttpResponse(status: status, body: body, currentVersion: "0.8.0"),
                expected
            )
        }
        XCTAssertEqual(
            AuroraUpdateChecker.evaluateHttpResponse(status: 200, body: release("0.8.0"), currentVersion: ""),
            AuroraUpdateChecker.unknownCurrentVersion
        )
    }
}
