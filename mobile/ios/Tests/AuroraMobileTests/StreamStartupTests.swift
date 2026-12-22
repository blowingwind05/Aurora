// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import XCTest
@testable import AuroraMobileKit

final class StreamStartupTests: XCTestCase {
    typealias Service = AuroraProtocolService

    func testOnlyExplicitDenialRequestsGrant() {
        let uuid = UUID().uuidString
        func classify(_ body: String, status: String = "200") -> Service.StartupProbe {
            let xml = "<root status_code=\"\(status)\">\(body)</root>"
            return Service.classifyServerInfo(Data(xml.utf8), expectedUUID: uuid, rtt: 10)
        }
        let fields = "<uniqueid>\(uuid)</uniqueid><hostname>PC</hostname><appversion>7</appversion>"
        guard case .paired = classify(fields + "<PairStatus>1</PairStatus>"),
              case .unauthorized = classify(fields + "<PairStatus>0</PairStatus>"),
              case .unauthorized = classify("", status: "401"),
              case .unauthorized = classify("", status: "403"),
              case .unavailable = classify("", status: "503"),
              case .unavailable = classify(fields + "<PairStatus>?</PairStatus>"),
              case .unavailable = classify(fields + "<PairStatus>0</PairStatus><PairStatus>1</PairStatus>"),
              case .mismatch = classify("<uniqueid>\(UUID().uuidString)</uniqueid>", status: "401")
        else { return XCTFail("Unexpected pairing decision") }
    }

    func testDesktopHintsApplyOnlyToNewDefaultDesktop() throws {
        let uuid = UUID().uuidString
        func server(_ hints: String) throws -> Service.ServerInfo {
            let xml = """
            <root status_code="200"><uniqueid>\(uuid)</uniqueid><PairStatus>1</PairStatus>
            <hostname>PC</hostname><appversion>7</appversion>\(hints)</root>
            """
            return try XCTUnwrap(Service.parsePairedServerInfo(Data(xml.utf8), host: "100.64.0.9",
                                                                expectedUUID: uuid, rtt: 1))
        }
        let info = try server("<AuroraDesktopAppId>42</AuroraDesktopAppId><AuroraRtspBatch>1</AuroraRtspBatch>")
        XCTAssertTrue(info.rtspBatch)
        XCTAssertEqual(info.launchAppID(requested: nil, continuing: nil), 42)
        XCTAssertEqual(info.launchAppID(requested: 61, continuing: nil), 61)
        XCTAssertEqual(info.launchAppID(requested: 61, continuing: 73), 73)
        for hints in ["", "<AuroraDesktopAppId>0</AuroraDesktopAppId>",
                      "<AuroraDesktopAppId>2147483648</AuroraDesktopAppId><AuroraRtspBatch>2</AuroraRtspBatch>"] {
            let fallback = try server(hints)
            XCTAssertFalse(fallback.rtspBatch)
            XCTAssertEqual(fallback.launchAppID(requested: nil, continuing: nil), AuroraDevice.desktopAppID)
        }
    }

    func testBatchHintOnlyFillsMissingOffer() {
        let legacy = "&corever=1"
        let offer = legacy + "&auroraBatch=1"
        XCTAssertEqual(Service.launchExtensions(core: legacy, advertised: false), legacy)
        XCTAssertEqual(Service.launchExtensions(core: legacy, advertised: true), offer)
        for advertised in [true, false] {
            XCTAssertEqual(Service.launchExtensions(core: offer, advertised: advertised), offer)
        }
        let disabled = legacy + "&auroraBatch=0"
        XCTAssertEqual(Service.launchExtensions(core: disabled, advertised: true), disabled)
    }

    func testConnectionPhasesAreOneShotAndOrdered() {
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        XCTAssertEqual(StreamConnectionPhase.allCases.map(\.rawValue),
                       ["正在选择线路…", "正在验证设备…", "正在启动远程桌面…", "正在接收画面…"])
        XCTAssertNil(session.connectionPhase)
        session.connectionPhase = .route
        session.advanceConnection(to: .launch)
        XCTAssertEqual(session.connectionPhase, .route)
        session.advanceConnection(to: .verify)
        XCTAssertEqual(session.connectionPhase, .verify)
        session.advanceConnection(to: .launch)
        session.advanceConnection(to: .verify)
        XCTAssertEqual(session.connectionPhase, .launch)
        session.advanceConnection(to: .receive)
        session.playbackActive = true
        XCTAssertEqual(session.connectionPhase, .receive)
        session.advanceConnection(to: nil)
        session.playbackActive = false
        session.displayEpoch = UUID()
        for phase in StreamConnectionPhase.allCases { session.advanceConnection(to: phase) }
        XCTAssertNil(session.connectionPhase)
    }

    func testRejectsInvalidRouteHints() {
        XCTAssertEqual(MobileMediaRoute.startupCandidates(lan: "127.0.0.1", tailnet: "100.64.0.9"), ["100.64.0.9"])
        XCTAssertTrue(MobileMediaRoute.startupCandidates(lan: "100.64.0.9", tailnet: "192.168.1.8").isEmpty)
    }

    func testEarlyMismatchStopsFallback() async {
        let result = await Service.selectStartup(["lan", "mesh"], stagger: .seconds(5)) { host, _ in
            XCTAssertEqual(host, "lan")
            return (.mismatch, nil)
        }
        guard case .mismatch = result.probe else { return XCTFail() }
    }

    func testFallbackStartsBeforeSilentLANFinishes() async {
        let result = await Service.selectStartup(["lan", "mesh"], stagger: .milliseconds(10)) { host, _ in
            if host == "mesh" { return (.unauthorized, nil) }
            do { try await Task.sleep(for: .seconds(2)); XCTFail("Fallback waited for LAN") }
            catch { XCTAssertTrue(Task.isCancelled) }
            return (.unavailable, nil)
        }
        guard case .unauthorized = result.probe else { return XCTFail() }
    }

    func testObservedMismatchOverridesConcurrentReply() async {
        let result = await Service.selectStartup(["lan", "mesh"], stagger: .milliseconds(10)) { host, _ in
            if host == "mesh" { return (.unauthorized, nil) }
            try? await Task.sleep(for: .seconds(2))
            return (.mismatch, nil)
        }
        guard case .mismatch = result.probe else { return XCTFail() }
    }

    func testSilenceDoesNotRequestGrant() async {
        let result = await Service.selectStartup(["lan", "mesh"]) { _, _ in (.unavailable, nil) }
        guard case .unavailable = result.probe else { return XCTFail() }
    }

    func testCapabilitiesBoundToVerifiedPeer() {
        let uuid = UUID().uuidString
        func host(_ peer: String) -> CompanionHost {
            let binding = CompanionBinding(peerID: peer, hostUUID: uuid, pin: String(repeating: "a", count: 64),
                                           name: "PC", platform: "windows")
            var result = CompanionDiscovery.offline(binding, address: "192.168.1.7")
            result.device.online = true
            result.device.canStream = true
            return result
        }
        var source = host("pc"), same = host("pc"), different = host("other")
        XCTAssertFalse(same.reuseCapabilities(from: source))
        source.apply(.init(hostname: "PC", os: "windows", arch: "amd64", agentVersion: "1",
                           features: ["power", "files"], displays: []))
        XCTAssertTrue(same.reuseCapabilities(from: source))
        XCTAssertTrue(same.device.supportsPower && same.device.supportsFiles)
        XCTAssertFalse(different.reuseCapabilities(from: source))
    }
}
