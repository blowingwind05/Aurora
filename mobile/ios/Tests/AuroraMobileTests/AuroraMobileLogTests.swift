// SPDX-License-Identifier: GPL-3.0-only
import XCTest
import UniformTypeIdentifiers
@testable import AuroraMobileKit

final class AuroraMobileLogTests: XCTestCase {
    private func directory() throws -> URL {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: false)
        addTeardownBlock { try? FileManager.default.removeItem(at: directory) }
        return directory
    }

    private func text(_ log: AuroraMobileLog) async throws -> String {
        let snapshot = try await log.export()
        return try XCTUnwrap(String(data: snapshot.data, encoding: .utf8))
    }

    func testHealthyPollsCompressButTimeoutAndRecoveryRemainVisible() async throws {
        let log = AuroraMobileLog(directory: try directory())
        for ms in [8, 14, 22] { log.poll(.devices, .ok, .init("elapsed_ms", ms)) }
        log.poll(.devices, .failed("timeout"))
        log.poll(.devices, .ok)
        let result = try await text(log)
        XCTAssertTrue(result.contains("repeats=2 avgMs=18 maxMs=22"))
        XCTAssertTrue(result.contains("context ageMs="))
        XCTAssertTrue(result.contains("devices.poll result=failed reason=timeout"))
        XCTAssertTrue(result.contains("devices.poll result=recovered outageMs="))
    }

    func testFilenameHeaderAndStartupUseLocalTimeAndMarketingVersion() async throws {
        let start = Date(timeIntervalSince1970: 0)
        let log = AuroraMobileLog(directory: try directory(), now: start,
                                  timeZone: try XCTUnwrap(TimeZone(secondsFromGMT: 8 * 3600)))
        let snapshot = try await log.export(at: start.addingTimeInterval(61))
        XCTAssertEqual(snapshot.filename, "Aurora-19700101-080101.txt")
        XCTAssertEqual(AuroraLogDocument.readableContentTypes, [.plainText])
        let document = AuroraLogDocument(data: snapshot.data)
        let lines = try XCTUnwrap(String(data: document.data, encoding: .utf8)).components(separatedBy: "\n")
        let version = AuroraUpdateChecker.currentAppVersion().prefix { $0.isNumber || $0 == "." }
        XCTAssertEqual(lines.count, 8)
        guard lines.count == 8 else { return }
        XCTAssertEqual(lines[0], "导出时间：1970-01-01T08:01:01.000+08:00")
        XCTAssertEqual(lines[1], "Aurora 版本：\(version)")
        XCTAssertTrue(lines[2].hasPrefix("设备型号："))
        XCTAssertTrue(lines[3].hasPrefix("系统版本："))
        XCTAssertTrue(lines[4].hasPrefix("架构："))
        XCTAssertEqual(lines[5], "")
        XCTAssertEqual(lines[6], "1970-01-01T08:00:00.000+08:00 app.start version=\(version)")
    }

    func testRotationRetainsNewestThreeInOrderAndPreservesStartupOnce() async throws {
        XCTAssertEqual(AuroraMobileLog.fileLimit, 2 * 1024 * 1024)
        let root = try directory()
        // Each event fits alone but two cannot share a file.
        let log = AuroraMobileLog(directory: root, limit: 96)
        for index in 1...8 { log.record("rotation", .ok, .init("sequence", index)) }
        let exported = try await text(log)
        let files = try FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)
        XCTAssertEqual(files.count, 3)
        for file in files {
            let data = try Data(contentsOf: file)
            XCTAssertLessThanOrEqual(data.count, 96)
            XCTAssertEqual(data.last, 10)
        }
        let events = exported.components(separatedBy: "\n").filter { $0.contains("rotation result=") }
        XCTAssertEqual(events.map { String($0.suffix(10)) }, ["sequence=6", "sequence=7", "sequence=8"])
        XCTAssertEqual(exported.components(separatedBy: "app.start version=").count, 2)
        XCTAssertEqual(exported.components(separatedBy: "\n").dropFirst(6).first?.contains("app.start"), true)
    }

    func testExactLimitRotatesOnlyOnNextCompleteLine() async throws {
        let root = try directory()
        let reference = AuroraMobileLog(directory: try directory(), timeZone: .gmt)
        reference.record("boundary", .ok)
        let sample = try await text(reference)
        let size = try XCTUnwrap(sample.components(separatedBy: "\n\n").last).utf8.count
        let log = AuroraMobileLog(directory: root, limit: size, timeZone: .gmt)
        log.record("boundary", .ok)
        _ = try await log.export()
        let active = root.appendingPathComponent("events-0.log")
        let previous = root.appendingPathComponent("events-1.log")
        let full = try Data(contentsOf: active)
        XCTAssertEqual(full.count, size)
        XCTAssertFalse(FileManager.default.fileExists(atPath: previous.path))
        log.record("next", .ok)
        _ = try await log.export()
        XCTAssertEqual(try Data(contentsOf: previous), full)
        XCTAssertTrue(try String(contentsOf: active, encoding: .utf8).hasSuffix("next result=ok\n"))
    }

    func testConcurrentProducersWriteOneCompleteLinePerEvent() async throws {
        let log = AuroraMobileLog(directory: try directory())
        await withTaskGroup(of: Void.self) { group in
            for index in 0..<64 {
                group.addTask { log.record("concurrent", .ok, .init("index", index)) }
            }
        }
        let result = try await text(log)
        let indexes = result.components(separatedBy: "\n").compactMap { line -> Int? in
            guard let marker = line.range(of: " concurrent result=ok index=") else { return nil }
            return Int(line[marker.upperBound...])
        }
        XCTAssertEqual(indexes.sorted(), Array(0..<64))
    }

    func testSnapshotsAreOrderedIndependentAndExcludeOtherFilesAcrossLaunches() async throws {
        let root = try directory()
        try Data("private".utf8).write(to: root.appendingPathComponent("other.log"))
        let first = AuroraMobileLog(directory: root)
        first.record("before", .ok)
        let saved = try await first.export()
        let second = AuroraMobileLog(directory: root)
        second.record("after", .ok)
        let next = try await text(second)
        XCTAssertFalse(String(decoding: saved.data, as: UTF8.self).contains("after"))
        XCTAssertFalse(next.contains("private"))
        XCTAssertEqual(next.components(separatedBy: "app.start version=").count, 3)
        let before = try XCTUnwrap(next.range(of: "before result=ok"))
        let after = try XCTUnwrap(next.range(of: "after result=ok"))
        XCTAssertLessThan(before.lowerBound, after.lowerBound)
    }

    func testEveryPollIsLoggedAndRecoveryBelongsToItsOwnPollAndSession() async throws {
        let log = AuroraMobileLog(directory: try directory())
        log.accountPoll(.connected, hasProfile: true, offline: true)
        log.poll(.devices, .ok)
        log.accountPoll(.starting, hasProfile: false, offline: false)
        log.accountPoll(.connected, hasProfile: true, offline: false)
        log.accountPoll(.connected, hasProfile: true, offline: false)
        log.poll(.devices, .failed("no_status"))
        log.poll(.devices, .ok)
        log.pathPoll(nil, elapsed: 10)
        log.resetStreamPolls()
        log.pathPoll("direct", elapsed: 30)
        let events = try await text(log)
        XCTAssertEqual(events.components(separatedBy: "account.poll ").count, 5)
        XCTAssertTrue(events.contains("account.poll result=failed reason=offline stage=network"))
        XCTAssertTrue(events.contains("account.poll result=pending state=starting"))
        XCTAssertTrue(events.contains("account.poll result=recovered state=connected"))
        XCTAssertTrue(events.contains("account.poll result=ok state=connected"))
        XCTAssertTrue(events.contains("devices.poll result=recovered"))
        XCTAssertTrue(events.contains("path.poll result=ok path=p2p"))
        XCTAssertFalse(events.contains("path.poll result=recovered"))
    }

    func testFailureCodesAndAllowlistedNetworkAndDisplayResults() async throws {
        let root = try directory()
        let log = AuroraMobileLog(directory: root)
        let secret = "private-host alice@example.com https://login.example/token\ninjected"
        log.record("route.selected", .ok, .route("192.168.17.8"))
        log.record("route.selected", .ok, .route("100.64.1.23"))
        log.record("route.selected", .ok, .route("2001:db8::9"))
        log.pathPoll(secret, elapsed: 42)
        log.pathPoll("derp", elapsed: 3000)
        log.pathPoll("peer-relay", elapsed: 5)
        log.updateCheck(secret)
        log.updateCheck(AuroraUpdateChecker.upToDate, source: .cnb, elapsedMs: 72)
        log.controlFailure(endpoint: secret, httpStatus: 418)
        log.controlFailure(endpoint: "aurora-session-displays-v2", error: URLError(.timedOut))
        log.controlFailure(endpoint: "launch", httpStatus: 503)
        log.grantFailure(NSError(domain: secret, code: 7, userInfo: [NSLocalizedDescriptionKey: secret]))
        log.streamStageFailure(4, code: -7)
        log.streamTermination(-105)
        let inventory = try XCTUnwrap(DisplayInventory.parse(Data("""
        {"status":"ok","activeDisplayId":42,"canCreate":true,"canSelect":true,"displays":[
          {"id":42,"kind":"physical","name":"private-host","ready":true,"removable":false,
           "selectable":true,"width":1920,"height":1080}]}
        """.utf8)))
        log.displayPoll(.list, nil, deadline: nil)
        log.displayPoll(.list, inventory, deadline: nil)
        log.displayPoll(.list, inventory, deadline: nil)
        log.safetyReply(.finish, .noResponse)
        let body = try await text(log)
        XCTAssertTrue(body.contains("update.check result=ok state=current source=cnb elapsed_ms=72"))
        for expected in ["route=lan", "route=tailscale", "route=public_ipv6",
                         "path.poll result=failed reason=stale", "path.poll result=recovered path=peer_relay",
                         "reason=timeout stage=displays code=-1001", "reason=http_status stage=launch code=503",
                         "reason=rtsp_handshake stage=4 code=-7", "reason=transport_lost code=-105",
                         "displays.poll result=failed reason=no_valid_reply", "displays.poll result=recovered",
                         "displays.poll result=ok action=list count=1", "stream.finish result=failed reason=no_reply"] {
            XCTAssertTrue(body.contains(expected), expected)
        }
        let disk = try String(contentsOf: root.appendingPathComponent("events-0.log"), encoding: .utf8)
        for token in ["192.168.17.8", "100.64.1.23", "2001:db8", "private-host", "alice@", "https://", "injected", "code=418"] {
            XCTAssertFalse(body.contains(token))
            XCTAssertFalse(disk.contains(token))
        }
    }

    func testStorageFailureDoesNotExportAnEmptySuccess() async throws {
        let file = try directory().appendingPathComponent("not-a-directory")
        try Data("private".utf8).write(to: file)
        let log = AuroraMobileLog(directory: file)
        do {
            _ = try await log.export()
            XCTFail("Unreadable storage must fail")
        } catch {
            XCTAssertEqual(try Data(contentsOf: file), Data("private".utf8))
        }
    }

    func testExporterCancellationIsSilentOnlyForCancellation() {
        XCTAssertTrue(AuroraLogDocument.cancelled(CancellationError()))
        XCTAssertTrue(AuroraLogDocument.cancelled(CocoaError(.userCancelled)))
        XCTAssertTrue(AuroraLogDocument.cancelled(URLError(.cancelled)))
        XCTAssertFalse(AuroraLogDocument.cancelled(CocoaError(.fileWriteOutOfSpace)))
        XCTAssertFalse(AuroraLogDocument.cancelled(URLError(.timedOut)))
    }
}
