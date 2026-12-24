// SPDX-License-Identifier: GPL-3.0-only
import XCTest
import ImageIO
import AuroraCoreC
@testable import AuroraMobileKit

final class StreamPreferenceTests: XCTestCase {
    func testLaunchReservesOneControllerForHotPlug() throws {
        let fields = try XCTUnwrap(AuroraProtocolService.launchFields(
            width: 1920, height: 1080, fps: 60, hdrEnabled: false,
            yuv444Enabled: false, muteHostSpeakers: true, surround51: false))
        XCTAssertTrue(fields.contains("&remoteControllersBitmap=1&gcmap=1&gcpersist=0"))
    }

    func testReceiveStatsAreIndependentOfQualitySettings() {
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true),
                                          fps: 120, bitrateKbps: 30000)
        XCTAssertTrue(session.hudText.contains("— FPS"))
        XCTAssertTrue(session.hudText.contains("— Mbps"))
        XCTAssertEqual(session.latencyLabel, "—")
        session.receiveStats = StreamReceiveStats(fpsHundredths: 5994, receivedKbps: 12345, rttMs: 0)
        XCTAssertEqual(session.latencyLabel, "0")
        XCTAssertTrue(session.capsuleSummary.contains("59.9 FPS"))
        XCTAssertTrue(session.hudText.contains("59.9 FPS"))
        XCTAssertTrue(session.hudText.contains("12.345 Mbps"))
        session.receiveStats = StreamReceiveStats(fpsHundredths: 5995, receivedKbps: 0)
        XCTAssertEqual(session.receiveFPSLabel, "60.0")
        XCTAssertEqual(session.receiveMbpsLabel, "0")
        session.receiveStats = nil
        XCTAssertEqual(session.latencyLabel, "—")
        XCTAssertEqual(session.receiveFPSLabel, "—")
        XCTAssertEqual(session.receiveMbpsLabel, "—")
        XCTAssertEqual(session.fps, 120)
        XCTAssertEqual(session.bitrateKbps, 30000)
    }

    func testPowerUsesCurrentStreamFirst() {
        let lan = "192.168.1.7", mesh = "100.64.0.9", v6 = "2001:db8::7"
        XCTAssertEqual(MobileMediaRoute.powerRoutes(active: mesh, lan: lan, tailnet: mesh), [mesh, lan])
        XCTAssertEqual(MobileMediaRoute.powerRoutes(active: v6, lan: lan, tailnet: mesh), [v6, lan, mesh])
        XCTAssertEqual(MobileMediaRoute.powerRoutes(active: nil, lan: lan, tailnet: mesh), [lan, mesh])
        XCTAssertEqual(MobileMediaRoute.powerRoutes(active: nil, lan: nil, tailnet: nil), [])
    }

    func testInitialRouteOrder() {
        XCTAssertEqual(MobileMediaRoute.candidates(lan: "192.168.1.7", tailnet: "100.64.0.9"),
                       ["192.168.1.7", "100.64.0.9"])
        XCTAssertEqual(MobileMediaRoute.candidates(lan: nil, tailnet: "100.64.0.9"), ["100.64.0.9"])
        XCTAssertTrue(MobileMediaRoute.candidates(lan: nil, tailnet: nil).isEmpty)
    }

    private func inventory(_ id: UInt32, fps: Int32 = 60, width: Int32 = 1920,
                           supported: Bool = true, pending: Bool = false) throws -> DisplayInventory {
        let transition = pending ? #""pendingDisplayId":42,"switchGeneration":8,"# : ""
        let wire = """
        {"status":"ok","activeDisplayId":\(id),\(transition)
         "canCreate":true,"canSelect":true,"canConfigure":true,"canSetFps":\(supported),
         "videoWidth":\(width),"videoHeight":1080,"videoFps":\(fps),"displays":[
          {"id":42,"kind":"physical","name":"Main","ready":true,"removable":false,
           "selectable":false,"width":3840,"height":2160,"refreshRate":120},
          {"id":17,"kind":"virtual","name":"Aux","ready":true,"removable":true,
           "selectable":\(!pending),"width":2560,"height":1440,"refreshRate":59.94}]}
        """
        return try XCTUnwrap(DisplayInventory.parse(Data(wire.utf8)))
    }

    private func wideDisplay(width: Int = 3440, height: Int = 1440, configure: Bool = true,
                             extra: String = "") throws -> DisplayInventory {
        let wire = """
        {"status":"ok","activeDisplayId":42,\(extra)
         "canCreate":false,"canConfigure":\(configure),"canSetFps":false,
         "videoWidth":\(width),"videoHeight":\(height),"videoFps":90,"displays":[
          {"id":42,"kind":"physical","name":"Wide","ready":true,"removable":false,
           "width":3440,"height":1440,"refreshRate":165}]}
        """
        return try XCTUnwrap(DisplayInventory.parse(Data(wire.utf8)))
    }

    func testLatestQualityChoicesWaitForFreshInventory() throws {
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        session.displayEpoch = UUID()
        session.playbackActive = true
        session.updateDisplays(try inventory(42), flow: .init(.list), busy: false)
        session.pendingResolution = .p720
        session.switchingDisplay = true
        XCTAssertFalse(session.canEditDisplays)
        XCTAssertTrue(session.offersFps(120))
        session.choices.fps = 120
        XCTAssertTrue(session.offersFps(60))
        session.choices.fps = 60
        session.choices.resolution = .p1440
        session.choices.bitrate = 15000
        session.choices.bitrate = 20000
        session.choices.adaptive = false
        XCTAssertEqual(session.choices.takeNext(settled: false), .bitrate(20000))
        XCTAssertEqual(session.choices.takeNext(settled: false), .adaptive(false))
        XCTAssertNil(session.choices.takeNext(settled: false))
        XCTAssertEqual(session.choices.takeNext(settled: true), .resolution(.p1440))
        XCTAssertEqual(session.choices.takeNext(settled: true), .fps(60))
        XCTAssertNil(session.choices.takeNext(settled: true))
        session.watchOnly = true
        XCTAssertFalse(session.offersFps(120))
        XCTAssertFalse(session.qualityPreview.canAdjustBitrate)
    }

    func testChromaReversalAndPrivacyRollbackAreSessionScoped() throws {
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        session.displayEpoch = UUID()
        session.playbackActive = true
        let inventory = try wideDisplay(extra: #""videoChroma":420,"canConfigureChroma":true,"#)
        session.updateDisplays(inventory, flow: .init(.list), busy: false)
        session.pendingResolution = .followHost
        session.pendingChroma = .c444
        session.switchingDisplay = true
        XCTAssertTrue(session.offersChroma(.c420, mode: .followHost))
        session.choices.chroma = .c420
        XCTAssertEqual(session.selectedChroma, .c420)
        session.device.supportsPrivacy = true
        session.desiredPrivacy = .off
        let on = PrivacyProtectionMode.screensaver.protocolMode
        XCTAssertEqual(session.settlePrivacy(action: on, confirmed: .screensaver), .off)
        XCTAssertEqual(session.selectedPrivacy, .off)
        XCTAssertNil(session.settlePrivacy(action: PrivacyProtectionMode.off.protocolMode, confirmed: nil))
        XCTAssertEqual(session.selectedPrivacy, .screensaver)
        XCTAssertFalse(session.privacyConfirmed)
        session.desiredPrivacy = .off
        session.clearSettingChoices()
        XCTAssertEqual(session.choices, .init())
        XCTAssertNil(session.selectedPrivacy)
    }

    func testFormatSelectionUsesIntersectionAndLastExplicitChoice() throws {
        let host = try wideDisplay(extra: #""videoFormat":1,"videoFormats":2565,"#)
        let hdr = VideoIntent(hdr: true, chroma: .c444, hdrLast: true)
        let wide = VideoIntent(hdr: true, chroma: .c444, hdrLast: false)
        XCTAssertEqual(host.videoChroma, .c420)
        XCTAssertEqual(host.formatChange(hdr, mode: .p720, local: 0xF05)?.format, 0x800)
        XCTAssertEqual(host.formatChange(wide, mode: .p720, local: 0xF05)?.format, 0x800)
        XCTAssertEqual(host.formatChange(hdr, mode: .p720, local: 0x205)?.format, 0x200)
        XCTAssertEqual(host.formatChange(wide, mode: .p720, local: 0x205)?.format, 4)
        XCTAssertNil(host.formatChange(hdr, mode: .p720, local: 5))
        XCTAssertNil(host.formatChange(wide, mode: .p720, local: 0x201))
        for extra in [#""videoFormat":1,"#, #""videoFormats":513,"#,
                      #""videoFormat":3,"videoFormats":513,"#,
                      #""videoFormat":1,"videoChroma":444,"videoFormats":513,"#] {
            XCTAssertNil(try wideDisplay(extra: extra).formatChange(hdr, mode: .p720, local: 0xF05))
        }
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        session.localFormats = 0x205
        session.displayEpoch = UUID()
        session.playbackActive = true
        session.updateDisplays(host, flow: .init(.list), busy: false)
        session.confirmVideoFormat(512, hdrSignal: false)
        XCTAssertFalse(session.hdrActive)
        session.confirmVideoFormat(512, hdrSignal: true)
        XCTAssertTrue(session.hdrActive)
        session.confirmVideoFormat(1, hdrSignal: true)
        session.choices.video = session.videoIntent(hdr: true)
        XCTAssertEqual(session.videoIntent(chroma: .c444), wide)
        session.choices.video = wide
        XCTAssertEqual(session.videoIntent(hdr: true), hdr)
        XCTAssertFalse(session.hdrActive)
        XCTAssertEqual(session.codecLabel, "H.264")
        session.watchOnly = true
        XCTAssertNil(session.videoPlan(wide, mode: .p720))
    }

    func testFormatNeedsPresentationAndExactSettledVFAndRestoresOnce() throws {
        let old = try wideDisplay(extra: #""videoFormat":1,"videoFormats":513,"#)
        let pending = try wideDisplay(extra: #""pendingDisplayId":42,"switchGeneration":8,"firstFrame":0,"videoFormat":1,"#)
        let applied = try wideDisplay(extra: #""switchGeneration":8,"videoFormat":512,"#)
        let intent = VideoIntent(hdr: true, chroma: .c420, hdrLast: true)
        let change = try XCTUnwrap(old.formatChange(intent, mode: .p720, local: 513))
        let request = try XCTUnwrap(DisplayInventory.Command.configure(change).requestFields())
        XCTAssertTrue(request.query.hasSuffix("&chroma=420&format=512"))
        XCTAssertTrue(request.legacy.isEmpty)
        let restore = try XCTUnwrap(change.rollback)
        XCTAssertNil(restore.rollback)
        XCTAssertTrue(try XCTUnwrap(DisplayInventory.Command.configure(restore).requestFields())
            .query.hasSuffix("&chroma=420&format=1"))
        for (reply, presented, success) in [(old, true, false), (applied, false, false), (applied, true, true)] {
            var flow = DisplayInventory.Flow(.configure(change))
            XCTAssertTrue(flow.advance(pending).0.present)
            XCTAssertFalse(flow.advance(pending).0.present)
            let step = flow.advance(reply, chromaPresented: presented).0
            XCTAssertFalse(step.busy)
            XCTAssertEqual(step.failed, !success)
        }
    }

    func testAV1FailureHandsOffWithoutChangingSavedIntent() throws {
        let display = try wideDisplay(extra: #""videoFormat":8192,"videoFormats":8961,"#)
        let hevc = try XCTUnwrap(display.av1Fallback(failed: 8192, mode: .p720, local: 0xf301))
        XCTAssertEqual(hevc.format, 512)
        XCTAssertEqual(hevc.previousFormat, 8192)
        XCTAssertNil(hevc.intent)
        XCTAssertEqual(display.av1Fallback(failed: 8192, mode: .p720, local: 1)?.format, 1)
        XCTAssertNil(display.av1Fallback(failed: 4096, mode: .p720, local: 1))
        XCTAssertNil(display.av1Fallback(failed: 8192, mode: .p720, local: 0xf000))
        XCTAssertNil(try wideDisplay().av1Fallback(failed: 8192, mode: .p720, local: 1))
    }

    func testChromaRequiresKnownModeAndBothCapabilities() throws {
        let current = try wideDisplay(width: 1920, height: 1080, extra: #""videoChroma":420,"canConfigureChroma":true,"#)
        XCTAssertNil(current.chromaChange(.c420, mode: .followHost, supports444: true))
        XCTAssertNil(current.chromaChange(.c444, mode: .followHost, supports444: false))
        for extra in ["", #""videoChroma":420,"#, #""videoChroma":"420","canConfigureChroma":true,"#,
                      #""videoChroma":422,"canConfigureChroma":true,"#, #""videoChroma":420,"canConfigureChroma":false,"#] {
            let display = try wideDisplay(extra: extra)
            XCTAssertNil(display.chromaChange(.c444, mode: .followHost, supports444: true))
            XCTAssertNotNil(display.resize(.p720))
        }
        let plan = try XCTUnwrap(current.chromaChange(.c444, mode: .followHost, supports444: true))
        let fields = try XCTUnwrap(DisplayInventory.Command.configure(plan).requestFields())
        XCTAssertEqual(fields.query, "operation=configure&id=42&width=1920&height=1080&fps=90&chroma=444")
        XCTAssertTrue(fields.legacy.isEmpty)
        let support = ChromaSupport(h264: false, hevc: true)
        XCTAssertFalse(support.available(.h264, hdr: false))
        XCTAssertFalse(support.available(.hevc, hdr: true))
        XCTAssertTrue(support.available(.hevc, hdr: false))
    }

    func testChromaUnsupportedDoesNotFallbackOrReconnect() async throws {
        let current = try wideDisplay(extra: #""videoChroma":420,"canConfigureChroma":true,"#)
        let plan = try XCTUnwrap(current.chromaChange(.c444, mode: .followHost, supports444: true))
        var count = 0
        let reply = await AuroraProtocolService.displayExchange(.configure(plan)) { _, query in
            count += 1
            XCTAssertTrue(query.hasSuffix("&chroma=444"))
            return (404, Data(#"{"status":"unsupported","canCreate":false,"displays":[]}"#.utf8))
        }
        XCTAssertEqual(count, 1)
        var flow = DisplayInventory.Flow(.configure(plan))
        XCTAssertTrue(flow.advance(reply).0.failed)
        XCTAssertNil(flow.resize)
    }

    func testChromaNeedsMatchingSettledInventoryAndLocalPresentation() throws {
        let old = try wideDisplay(extra: #""videoChroma":420,"canConfigureChroma":true,"#)
        let plan = try XCTUnwrap(old.chromaChange(.c444, mode: .p720, supports444: true))
        let pending = try wideDisplay(extra: #""pendingDisplayId":42,"switchGeneration":8,"firstFrame":0,"videoChroma":420,"#)
        let applied = try wideDisplay(extra: #""switchGeneration":8,"videoChroma":444,"canConfigureChroma":true,"#)
        let missing = try wideDisplay(extra: #""switchGeneration":8,"#)
        for (reply, presented, success) in [(old, true, false), (missing, true, false),
                                            (applied, false, false), (applied, true, true)] {
            var flow = DisplayInventory.Flow(.configure(plan))
            XCTAssertTrue(flow.advance(nil).0.busy)
            XCTAssertTrue(flow.advance(pending).0.present)
            XCTAssertFalse(flow.advance(pending).0.present)
            let (step, next) = flow.advance(reply, chromaPresented: presented)
            XCTAssertFalse(step.busy)
            XCTAssertEqual(step.failed, !success)
            XCTAssertEqual(next, .list)
        }
        let restore = try XCTUnwrap(applied.chromaChange(.c420, mode: .p720, supports444: false))
        XCTAssertTrue(try XCTUnwrap(DisplayInventory.Command.configure(restore).requestFields()).query.hasSuffix("&chroma=420"))
    }

    func testResizeUsesActiveAspectAndEncoderRateWithoutChangingCadence() throws {
        let display = try wideDisplay()
        let plan = try XCTUnwrap(display.resize(.p1080))
        XCTAssertEqual(plan.width, 2580)
        XCTAssertEqual(plan.height, 1080)
        XCTAssertEqual(plan.fps, 90)
        let fields = try XCTUnwrap(DisplayInventory.Command.configure(plan).requestFields())
        XCTAssertEqual(fields.path, "aurora-session-displays")
        XCTAssertEqual(fields.query, "operation=configure&id=42&width=2580&height=1080&fps=90")
        XCTAssertTrue(fields.legacy.isEmpty)
        XCTAssertNil(display.cadence(target: 42, fps: 60))
        let unsupported = try wideDisplay(configure: false)
        XCTAssertNil(unsupported.resize(.p720))
        for mode in [HostResolutionMode.followHost, .p1440] {
            let same = try XCTUnwrap(unsupported.resize(mode))
            XCTAssertFalse(same.requiresWrite)
            XCTAssertNil(DisplayInventory.Command.configure(same).requestFields())
        }
        XCTAssertNil(try wideDisplay(width: 1919).resize(.p720))
        let scaled = try wideDisplay(width: 1280, height: 720)
        XCTAssertEqual(scaled.resize(.p1080)?.width, 2580)
        XCTAssertEqual(scaled.resize(.followHost)?.width, 3440)
        XCTAssertEqual(scaled.resize(.fitScreen)?.width, 3984)
    }

    func testLostResizeResponseArmsOnceAndCommitsOnlyOnSettledList() throws {
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        session.displayEpoch = UUID()
        session.updateDisplays(try wideDisplay(), flow: .init(.list), busy: false)
        let old = session
        let plan = try XCTUnwrap(session.resizePlan(.p1080))
        var flow = DisplayInventory.Flow(.configure(plan))
        let (lost, read) = flow.advance(nil)
        XCTAssertTrue(lost.busy)
        XCTAssertEqual(lost.delay_ms, Int32(AURORA_DISPLAY_POLL_MS))
        XCTAssertEqual(read, .list)
        session.updateDisplays(nil, flow: flow, busy: lost.busy)
        XCTAssertEqual(session.pendingResolution, .p1080)
        XCTAssertFalse(session.canSwitchDisplay)
        XCTAssertNil(session.cadenceCommand(60))
        XCTAssertFalse(session.acceptsDisplayAction(from: old))
        let pending = try wideDisplay(extra: #""pendingDisplayId":42,"switchGeneration":8,"firstFrame":0,"#)
        let (arm, next) = flow.advance(pending)
        XCTAssertTrue(arm.busy && arm.present)
        XCTAssertEqual(next, .list)
        XCTAssertFalse(flow.advance(pending).0.present)
        session.updateDisplays(pending, flow: flow, busy: arm.busy)
        XCTAssertEqual(session.resolutionLabel, "3440×1440")
        let settled = try wideDisplay(width: 2580, height: 1080, extra: #""switchGeneration":8,"#)
        let (done, poll) = flow.advance(settled)
        XCTAssertFalse(done.busy || done.failed)
        XCTAssertEqual(poll, .list)
        XCTAssertNil(flow.deadline)
        session.updateDisplays(settled, flow: flow, busy: done.busy)
        XCTAssertNil(session.pendingResolution)
        XCTAssertEqual(session.resolutionLabel, "2580×1080")
        XCTAssertEqual(session.frameWidth, 2580)
        XCTAssertEqual(session.frameHeight, 1080)
        XCTAssertEqual(session.activeDisplay.width, 3440)
        XCTAssertTrue(session.canEditDisplays)
        session.pendingFps = 120
        XCTAssertNil(session.resizePlan(.p720))
    }

    func testResizeRejectsConflictRefusalAndTimeoutWithoutRetry() async throws {
        let plan = try XCTUnwrap(wideDisplay().resize(.p1080))
        let command = DisplayInventory.Command.configure(plan)
        var calls = 0
        let refusal = await AuroraProtocolService.displayExchange(command) { _, _ in
            calls += 1
            return (409, Data(#"{"status":"mode-unavailable","canCreate":false,"displays":[]}"#.utf8))
        }
        XCTAssertEqual(calls, 1)
        for reply in [try XCTUnwrap(refusal), try wideDisplay(extra: #""failedDisplayId":42,"#), try inventory(17)] {
            var flow = DisplayInventory.Flow(command)
            let (step, next) = flow.advance(reply)
            XCTAssertTrue(step.failed && !step.busy)
            XCTAssertNil(flow.resize)
            XCTAssertEqual(next, .list)
        }
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        session.displayEpoch = UUID()
        session.updateDisplays(try wideDisplay(), flow: .init(.list), busy: false)
        var timeout = DisplayInventory.Flow(command)
        session.updateDisplays(nil, flow: timeout, busy: true)
        XCTAssertEqual(session.pendingResolution, .p1080)
        for _ in 0..<52 {
            let (step, next) = timeout.advance(nil)
            XCTAssertTrue(step.busy && !step.present)
            XCTAssertEqual(next, .list)
        }
        XCTAssertTrue(timeout.advance(nil).0.failed)
        XCTAssertNil(timeout.resize)
        XCTAssertNil(timeout.deadline)
        session.updateDisplays(nil, flow: timeout, busy: false)
        XCTAssertNil(session.pendingResolution)
        XCTAssertFalse(session.switchingDisplay)
        XCTAssertEqual(session.resolutionLabel, "3440×1440")
    }

    func testDisplayCommandsUseSharedWireFormat() throws {
        let display = try inventory(42)
        let command = try XCTUnwrap(display.cadence(target: 42, fps: 120))
        let request = try XCTUnwrap(command.requestFields())
        XCTAssertEqual(request.path, "aurora-session-displays")
        XCTAssertEqual(request.query, "operation=cadence&id=42&width=1920&height=1080&fps=120")
        XCTAssertTrue(request.legacy.isEmpty)
        XCTAssertNil(display.cadence(target: 17, fps: 120))
        XCTAssertNil(display.cadence(target: 42, fps: 241))
        XCTAssertNil(try inventory(42, width: 1921).cadence(target: 42, fps: 60))
        XCTAssertNil(try inventory(42, supported: false).cadence(target: 42, fps: 120))
        XCTAssertNil(DisplayInventory.Command.remove(0).requestFields())
        XCTAssertEqual(DisplayInventory.Command.select(.max).requestFields()?.query, "operation=select&id=4294967295")
        let create = try XCTUnwrap(DisplayInventory.Command.create.requestFields())
        XCTAssertEqual(create.path, "aurora-session-displays-v2")
        XCTAssertEqual(create.legacy, "operation=create")
        let prefix = "operation=create&request="
        XCTAssertTrue(create.query.hasPrefix(prefix))
        XCTAssertGreaterThan(UInt32(create.query.dropFirst(prefix.count)) ?? 0, 0)
    }

    func testCadenceWaitAllowsOnlySelectionAndKeepsLastSelectableRows() async throws {
        let old = try inventory(42)
        let pending = try inventory(42, fps: 120, pending: true)
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        session.displayEpoch = UUID()
        session.updateDisplays(old, flow: .init(.list), busy: false)
        let source = session
        var flow = DisplayInventory.Flow(.cadence(42, 1920, 1080, 120))
        let (step, next) = flow.advance(pending)
        XCTAssertTrue(step.busy)
        XCTAssertFalse(step.present)
        XCTAssertEqual(next, .list)
        XCTAssertNil(flow.confirmedFps)
        session.updateDisplays(pending, flow: flow, busy: step.busy)
        XCTAssertTrue(session.acceptsDisplayAction(from: source))
        XCTAssertTrue(session.sessionDisplays.last?.selectable == true)
        XCTAssertFalse(session.canEditDisplays)
        XCTAssertFalse(session.canRemove(try XCTUnwrap(session.sessionDisplays.last)))
        var replies = [pending, old]
        let ready = await DisplayInventory.waitForSelection(from: 42, to: 17) { _ in replies.removeFirst() }
        XCTAssertTrue(ready)
        XCTAssertTrue(replies.isEmpty)
        session.displayEpoch = UUID()
        XCTAssertFalse(session.acceptsDisplayAction(from: source))
        session = source
        session.displayInventory = try inventory(17)
        XCTAssertFalse(session.acceptsDisplayAction(from: source))
        session.watchOnly = true
        XCTAssertFalse(session.canSwitchDisplay)
    }

    func testSwitchConsumesCadenceOnceUsingNewEncoderSize() throws {
        var flow = DisplayInventory.Flow(.select(17), interruptedFps: 120)
        let new = try inventory(17, width: 2560)
        XCTAssertEqual(flow.advance(new).1, .cadence(17, 2560, 1080, 120))
        XCTAssertNil(flow.confirmedFps)
        XCTAssertEqual(flow.advance(new).1, .list)
        XCTAssertTrue(flow.advance(try inventory(17, fps: 120)).0.busy)
        XCTAssertNil(flow.confirmedFps)
        let confirmed = try inventory(17, fps: 120, width: 2560)
        XCTAssertEqual(flow.advance(confirmed).1, .list)
        XCTAssertEqual(flow.confirmedFps, 120)
        XCTAssertNil(flow.pendingFps)
        XCTAssertEqual(flow.advance(confirmed).1, .list)
        XCTAssertNil(flow.confirmedFps)
    }

    func testSwitchSatisfiedUnsupportedFailedAndUnsolicited() throws {
        for actual: Int32 in [60, 120] {
            var flow = DisplayInventory.Flow(.select(17), interruptedFps: 120)
            let reply = try inventory(17, fps: actual, supported: false)
            XCTAssertEqual(flow.advance(reply).1, .list)
            XCTAssertEqual(flow.confirmedFps, actual == 120 ? actual : nil)
            XCTAssertNil(flow.pendingFps)
        }
        var rejected = DisplayInventory.Flow(.select(17), interruptedFps: 120)
        XCTAssertTrue(rejected.advance(try inventory(42, fps: 120)).0.failed)
        XCTAssertNil(rejected.confirmedFps)
        XCTAssertNil(rejected.pendingFps)
        var unsolicited = DisplayInventory.Flow(.cadence(42, 1920, 1080, 120))
        XCTAssertTrue(unsolicited.advance(try inventory(17, fps: 120)).0.failed)
        XCTAssertNil(unsolicited.pendingFps)
        XCTAssertNil(unsolicited.confirmedFps)
        _ = unsolicited.advance(try inventory(42, fps: 120))
        XCTAssertNil(unsolicited.confirmedFps)
    }

    func testCancelledObserverIgnoresLateSuccess() async throws {
        let late = try inventory(42, fps: 120)
        let task = Task {
            await DisplayInventory.waitForSelection(from: 42, to: 17) { _ in
                withUnsafeCurrentTask { $0?.cancel() }
                return late
            }
        }
        let accepted = await task.value
        XCTAssertFalse(accepted)
    }

    func testNoRetryAfterUnconfirmedFollowupOrSwitchForRemoval() throws {
        let switched = try inventory(17)
        var flow = DisplayInventory.Flow(.select(17), interruptedFps: 120)
        XCTAssertEqual(flow.advance(switched).1, .cadence(17, 1920, 1080, 120))
        for _ in 0..<15 { XCTAssertEqual(flow.advance(nil).1, .list) }
        XCTAssertNil(flow.pendingFps)
        XCTAssertEqual(flow.advance(try inventory(17, fps: 120)).1, .list)
        XCTAssertNil(flow.confirmedFps)
        var removal = DisplayInventory.Flow(.select(42), retiring: 17, interruptedFps: 120)
        XCTAssertEqual(removal.advance(try inventory(42, fps: 120)).1, .remove(17))
        XCTAssertNil(removal.confirmedFps)
        XCTAssertNil(removal.pendingFps)
    }

    func testDisplayInventoryDuringSwitch() throws {
        let wire = """
        {"status":"pending","activeDisplayId":42,"pendingDisplayId":17,"switchGeneration":99,
         "firstFrame":1874,"canCreate":false,"canSelect":false,"displays":[
          {"id":42,"kind":"physical","name":"Main","ready":true,"removable":true,
           "selectable":true,"width":1920,"height":1080,"refreshRate":60},
          {"id":17,"kind":"virtual","name":"Aux","ready":true,"removable":true,
           "selectable":true,"width":1920,"height":1080,"refreshRate":60}]}
        """
        let value = try XCTUnwrap(DisplayInventory.parse(Data(wire.utf8)))
        XCTAssertEqual(value.active?.id, 42)
        XCTAssertEqual(value.pendingDisplayId, 17)
        XCTAssertEqual(value.switchGeneration, 99)
        XCTAssertEqual(value.firstFrame, 1874)
        let fractional = wire.replacingOccurrences(of: "\"refreshRate\":60", with: "\"refreshRate\":59.94")
        let parsed = try XCTUnwrap(DisplayInventory.parse(Data(fractional.utf8)))
        XCTAssertEqual(parsed.displays[0].display(canSelect: false).refreshRate, 59.94, accuracy: 0.001)
        var flow = DisplayInventory.Flow(.select(17))
        XCTAssertTrue(flow.advance(value).0.present)
        XCTAssertFalse(flow.advance(value).0.present)
        let completed = wire.replacingOccurrences(of: "\"pending\"", with: "\"ok\"")
            .replacingOccurrences(of: "\"activeDisplayId\":42,\"pendingDisplayId\":17", with: "\"activeDisplayId\":17")
        let (step, next) = flow.advance(try XCTUnwrap(DisplayInventory.parse(Data(completed.utf8))))
        XCTAssertFalse(step.busy || step.failed)
        XCTAssertEqual(next, .list)
        XCTAssertFalse(value.displays[0].display(canSelect: value.canSelect).removable)
        XCTAssertFalse(value.displays[1].display(canSelect: value.canSelect).selectable)
        XCTAssertTrue(value.displays[1].display(canSelect: value.canSelect).removable)
        XCTAssertNil(DisplayInventory.parse(Data(wire.replacingOccurrences(of: "\"id\":17", with: "\"id\":42").utf8)))
        XCTAssertNil(DisplayInventory.parse(Data(wire.replacingOccurrences(of: "\"pending\"", with: "\"denied\"").utf8)))
    }

    func testSharedRateChoicesAndLegacyOverrides() throws {
        XCTAssertEqual(StreamPreferences.frameRates, [30, 60, 120, 144])
        XCTAssertEqual(StreamPreferences.defaultFPS, 60)
        XCTAssertEqual(StreamPreferences.bitrateRange, 500...150_000)
        let old = Data(#"{"hostKey":"pc","fps":90,"bitrateKbps":17321,"bitrateMbps":20}"#.utf8)
        var profile = try JSONDecoder().decode(HostStreamProfile.self, from: old)
        XCTAssertTrue(profile.adaptiveBitrate)
        XCTAssertEqual(profile.fps, StreamPreferences.defaultFPS)
        XCTAssertEqual(profile.bitrateKbps, 17_321)
        profile.fps = 30
        XCTAssertEqual(try JSONDecoder().decode(HostStreamProfile.self, from: JSONEncoder().encode(profile)), profile)
        profile.bitrateKbps = .max
        XCTAssertEqual(profile.bitrateKbps, StreamPreferences.bitrateRange.upperBound)
        profile.bitrateKbps = .min
        XCTAssertEqual(profile.bitrateKbps, StreamPreferences.bitrateRange.lowerBound)
        XCTAssertNil(try inventory(42).cadence(target: 42, fps: 90))
    }

    private func physical(_ fields: String, ready: Bool = true) throws -> DisplayInventory {
        let wire = """
        {"status":"ok",\(fields)"canCreate":false,"canSelect":false,"canConfigure":true,"canSetFps":true,
         "displays":[{"id":7,"kind":"physical","name":"Panel","ready":\(ready),
                      "removable":false,"selectable":false,"width":1920,"height":1080}]}
        """
        return try XCTUnwrap(DisplayInventory.parse(Data(wire.utf8)))
    }

    func testPhysicalListSurvivesMissingOrUnreadyCapture() throws {
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        session.displayEpoch = UUID()
        let snapshots = try [physical(""), physical(#""activeDisplayId":0,"#), physical(#""activeDisplayId":99,"#),
                             physical(#""activeDisplayId":7,"#, ready: false)]
        for value in snapshots {
            session.updateDisplays(try inventory(42), flow: .init(.list), busy: false)
            session.updateDisplays(value, flow: .init(.list), busy: false)
            XCTAssertEqual(session.sessionDisplays.map(\.id), ["7"])
            XCTAssertNil(session.selectedDisplayID)
            XCTAssertFalse(session.canSwitchDisplay)
            XCTAssertEqual(value.canSetFps, false)
        }
    }

    func testUnreadyPhysicalScreenWithoutDimensions() throws {
        let wire = """
        {"status":"ok","canCreate":false,"displays":[
          {"id":7,"name":"Panel","kind":"physical","ready":false,"removable":false}]}
        """
        let snapshot = try XCTUnwrap(DisplayInventory.parse(Data(wire.utf8)))
        XCTAssertNil(snapshot.active)
        XCTAssertEqual(snapshot.displays.map(\.name), ["Panel"])
        XCTAssertFalse(snapshot.canSelect)
    }

    func testIncompleteSwitchCannotArmOrConfirm() throws {
        var flow = DisplayInventory.Flow(.select(7))
        for fields in [#""pendingDisplayId":7,"firstFrame":9,"#,
                       #""pendingDisplayId":7,"switchGeneration":4,"firstFrame":-1,"#,
                       #""pendingDisplayId":99,"switchGeneration":4,"firstFrame":12,"#] {
            let value = try physical(#""activeDisplayId":7,"# + fields)
            XCTAssertTrue(value.unconfirmed)
            XCTAssertNil(value.firstFrame)
            let step = flow.advance(value).0
            XCTAssertTrue(step.busy)
            XCTAssertFalse(step.present)
        }
    }

    func testRestoreRejectsOldSingleDisplayAndReturnsToFourSecondPolling() throws {
        var topology = DisplayInventory.Topology()
        let initial = topology.revision
        XCTAssertEqual(topology.pollMilliseconds, 4000)
        topology.begin(previous: 42, displayOff: true)
        let off = topology.revision
        for _ in 0..<2 {
            var single: DisplayInventory? = try physical(#""activeDisplayId":7,"#)
            XCTAssertTrue(topology.accept(&single, requestedAt: off))
            XCTAssertEqual(single?.active?.kind, "virtual")
        }
        XCTAssertFalse(topology.pending)
        topology.begin(previous: 7, displayOff: false)
        let restored = topology.revision
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true),
                                          bitrateKbps: 17_321)
        for _ in 0..<2 {
            XCTAssertEqual(topology.pollMilliseconds, Int(AURORA_DISPLAY_POLL_MS))
            var dual: DisplayInventory? = try inventory(42)
            XCTAssertTrue(topology.accept(&dual, requestedAt: restored))
            session.updateDisplays(dual, flow: .init(.list), busy: false)
        }
        for revision in [initial, off] {
            var late: DisplayInventory? = try physical(#""activeDisplayId":7,"#)
            if topology.accept(&late, requestedAt: revision) {
                session.updateDisplays(late, flow: .init(.list), busy: false)
            }
        }
        XCTAssertEqual(session.sessionDisplays.map(\.id), ["42", "17"])
        XCTAssertEqual(session.selectedDisplayID, "42")
        XCTAssertEqual(session.bitrateKbps, 17_321)
        XCTAssertEqual(topology.pollMilliseconds, 4000)
    }

    func testFirstConnectionAndPerDeviceVideoSettings() throws {
        let suite = "Aurora.StreamPreferenceTests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        func load(_ key: String, cached: HostStreamProfile? = nil) -> HostStreamProfile {
            HostStreamProfile.load(key: key, cached: cached, input: .nativeTouch, defaults: defaults)
        }

        var first = load("pc")
        XCTAssertEqual(first.resolutionMode, .followHost)
        XCTAssertEqual(first.fps, 60)
        XCTAssertEqual(first.bitrateKbps, 10_000)
        XCTAssertFalse(first.yuv444Enabled)
        XCTAssertTrue(first.adaptiveBitrate)
        XCTAssertEqual(first.inputMode, .nativeTouch)
        XCTAssertNil(defaults.data(forKey: "aurora.hp.pc"))

        first.resolutionMode = .p1440
        first.fps = 120
        first.bitrateKbps = 42_000
        first.yuv444Enabled = true
        first.adaptiveBitrate = false
        first.save(to: defaults)
        XCTAssertEqual(load("pc"), first)
        var other = load("laptop", cached: first)
        XCTAssertEqual(other.resolutionMode, .followHost)
        XCTAssertEqual(other.fps, 60)
        XCTAssertEqual(other.bitrateKbps, 10_000)
        XCTAssertFalse(other.yuv444Enabled)
        XCTAssertTrue(other.adaptiveBitrate)
        other.resolutionMode = .p720
        other.fps = 30
        other.save(to: defaults)
        XCTAssertEqual(load("laptop"), other)
        XCTAssertEqual(load("pc"), first)
        first.yuv444Enabled = false
        first.adaptiveBitrate = true
        first.save(to: defaults)
        XCTAssertFalse(load("pc").yuv444Enabled)
        XCTAssertTrue(load("pc").adaptiveBitrate)
    }

    func testDefaultBitrateFollowsProfileUntilOverridden() throws {
        var profile = HostStreamProfile(hostKey: "pc")
        XCTAssertEqual(profile.bitrateKbps, 10_000)
        profile.resolutionMode = .p1080
        profile.fps = 120
        let data = try JSONEncoder().encode(profile)
        profile = try JSONDecoder().decode(HostStreamProfile.self, from: data)
        XCTAssertEqual(profile.bitrateKbps, 28_500)
        profile.bitrateKbps = 12_000
        profile.fps = 60
        XCTAssertEqual(profile.bitrateKbps, 12_000)
    }

    func testIgnoresObsoleteMbpsAndKeepsCurrentPreferences() throws {
        let old = Data(#"{"hostKey":"desktop","bitrateMbps":17,"streamVolumePercent":0,"playAudioOnPhone":false,"muteHostSpeakers":true,"fps":120}"#.utf8)
        var profile = try JSONDecoder().decode(HostStreamProfile.self, from: old)
        XCTAssertEqual(profile.bitrateKbps, StreamPreferences.defaultBitrate(.followHost, fps: 120))
        XCTAssertFalse(String(decoding: try JSONEncoder().encode(profile), as: UTF8.self).contains("bitrateMbps"))
        XCTAssertEqual(profile.fps, 120)
        XCTAssertFalse(String(decoding: try JSONEncoder().encode(profile), as: UTF8.self).contains("streamVolumePercent"))
        XCTAssertFalse(profile.playAudioOnPhone)
        XCTAssertTrue(profile.muteHostSpeakers)
        profile.bitrateKbps = 500
        let copy = try JSONDecoder().decode(HostStreamProfile.self, from: JSONEncoder().encode(profile))
        XCTAssertEqual(copy, profile)
    }

    func testWallpaperAndScreensaverResourcesAreDistinct() async throws {
        let presets = WallpaperChoice.builtInPresets
        XCTAssertEqual(Set(presets.map(\.id)).count, 8)
        XCTAssertEqual(WallpaperChoice.screensavers.first?.id, "aurora-gradient")
        XCTAssertEqual(WallpaperChoice.screensavers.map(\.id), ["aurora-gradient", "aurora-black", "aurora-gradient-icon", "aurora-black-icon", "aurora-gradient-caps", "aurora-black-caps", "aurora-paper", "aurora-blue"])
        XCTAssertTrue(Set(presets.map(\.id)).isDisjoint(with: WallpaperChoice.screensavers.map(\.id)))
        for item in presets + WallpaperChoice.screensavers {
            let thumbnail = await ScreensaverLibrary.shared.image(item, edge: 240)
            XCTAssertNotNil(thumbnail, item.id)
        }
        for item in WallpaperChoice.screensavers {
            let decoded = await ScreensaverLibrary.shared.image(item, edge: 3840)
            let image = try XCTUnwrap(decoded)
            XCTAssertEqual(image.width, 3840)
            XCTAssertEqual(image.height, 2160)
        }
    }

    func testTabSelection() {
        XCTAssertEqual(BottomTab.active(for: .settings), .more)
        XCTAssertEqual(BottomTab.active(for: .accounts), .account)
        XCTAssertEqual(BottomTab.active(for: .portForward, portFromDevice: true), .devices)
    }
}
