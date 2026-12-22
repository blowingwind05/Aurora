// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import AuroraCoreC

struct DisplayInventory: Decodable, Equatable, Sendable {
    struct Target: Decodable, Equatable, Sendable {
        let id: UInt32
        var name: String
        var kind: String
        let ready, selectable, removable: Bool
        let width, height: Int
        let refreshRate: Double?

        private enum CodingKeys: CodingKey {
            case id, name, kind, ready, selectable, removable, width, height, refreshRate
        }

        init(from decoder: Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            id = try c.decode(UInt32.self, forKey: .id)
            name = try c.decode(String.self, forKey: .name).trimmingCharacters(in: .whitespacesAndNewlines)
            kind = try c.decode(String.self, forKey: .kind)
            ready = try c.decode(Bool.self, forKey: .ready)
            removable = try c.decode(Bool.self, forKey: .removable)
            selectable = try c.decodeIfPresent(Bool.self, forKey: .selectable) ?? false
            width = try c.decodeIfPresent(Int.self, forKey: .width) ?? 0
            height = try c.decodeIfPresent(Int.self, forKey: .height) ?? 0
            refreshRate = try c.decodeIfPresent(Double.self, forKey: .refreshRate)
        }

        var output: aurora_output_t {
            aurora_output_t(id: id, width: Int32(clamping: width), height: Int32(clamping: height),
                            is_virtual: kind == "virtual", ready: ready, selectable: selectable)
        }

        func display(canSelect: Bool) -> RemoteDisplay {
            var result = RemoteDisplay(id: String(id), name: name, width: width, height: height,
                                       refreshRate: refreshRate.flatMap { $0 > 0 && $0 <= 1000 ? $0 : nil } ?? 0,
                                       isVirtual: kind == "virtual")
            result.selectable = canSelect && ready && selectable
            result.removable = result.isVirtual && removable
            return result
        }
    }

    let status: String
    let canCreate, canSelect: Bool
    let activeDisplayId, pendingDisplayId, displayId, failedDisplayId: UInt32?
    let switchGeneration, firstFrame: UInt32?
    let videoFormat, videoFormats: UInt32?
    let videoChroma: VideoChroma?
    let canConfigureChroma: Bool
    let canConfigure, canSetFps: Bool?
    let videoWidth, videoHeight, videoFps: Int32?
    private(set) var displays: [Target]
    let unconfirmed: Bool
    var rejected: Bool { status != "ok" && status != "pending" }
    var settled: Bool { status == "ok" && pendingDisplayId == nil && !unconfirmed }

    private enum CodingKeys: CodingKey {
        case status, canCreate, canSelect, activeDisplayId, pendingDisplayId, displayId, failedDisplayId
        case videoFormat, videoFormats
        case videoChroma, canConfigureChroma, switchGeneration, firstFrame, canConfigure, canSetFps, videoWidth, videoHeight, videoFps, displays
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let rows = try c.decode([Target].self, forKey: .displays)
        let pending = try? c.decode(UInt32.self, forKey: .pendingDisplayId)
        let frame = try? c.decode(UInt32.self, forKey: .firstFrame)
        func supplied(_ key: CodingKeys) -> Bool {
            c.contains(key) && (try? c.decodeNil(forKey: key)) == false
        }
        let request = aurora_display_inventory_t(
            selected: (try? c.decode(UInt32.self, forKey: .activeDisplayId)) ?? 0,
            pending: pending ?? 0, generation: (try? c.decode(UInt32.self, forKey: .switchGeneration)) ?? 0,
            has_pending: supplied(.pendingDisplayId), invalid_frame: supplied(.firstFrame) && frame == nil,
            can_select: try c.decodeIfPresent(Bool.self, forKey: .canSelect) ?? false,
            can_configure: try c.decodeIfPresent(Bool.self, forKey: .canConfigure) ?? false,
            can_set_fps: try c.decodeIfPresent(Bool.self, forKey: .canSetFps) ?? false)
        let caps = rows.map(\.output).withUnsafeBufferPointer {
            aurora_display_capabilities(request, $0.baseAddress, $0.count)
        }
        status = try c.decode(String.self, forKey: .status)
        // A refused configure may have no rows. Never use it as an inventory.
        let refusal = ["busy", "not-ready", "mode-unavailable", "switch-unavailable",
                       "incompatible-aspect", "unavailable", "unsupported", "invalid-request"].contains(status)
        guard refusal || (caps.valid && ["ok", "pending"].contains(status)),
              rows.allSatisfy({ !$0.name.isEmpty && $0.name.utf16.count <= 128 &&
                  ($0.kind == "physical" || $0.kind == "virtual") }) else {
            throw DecodingError.dataCorruptedError(forKey: .displays, in: c, debugDescription: "Invalid inventory")
        }
        displays = rows
        unconfirmed = caps.unconfirmed
        activeDisplayId = caps.active == 0 ? nil : caps.active
        pendingDisplayId = caps.unconfirmed ? nil : pending
        switchGeneration = request.generation == 0 ? nil : request.generation
        firstFrame = caps.unconfirmed || pending == nil ? nil : frame
        canSelect = caps.can_select
        let reported = try? c.decode(UInt32.self, forKey: .videoFormat)
        let sampling = (try? c.decode(UInt32.self, forKey: .videoChroma)).flatMap(VideoChroma.init(rawValue:))
        let derived = reported.flatMap { VideoChroma(rawValue: UInt32(aurora_video_format_chroma($0))) }
        videoFormat = derived != nil && (sampling == nil || sampling == derived) ? reported : nil
        videoFormats = try? c.decode(UInt32.self, forKey: .videoFormats)
        videoChroma = sampling ?? derived
        canConfigureChroma = (try? c.decode(Bool.self, forKey: .canConfigureChroma)) == true
        canConfigure = caps.can_configure
        canSetFps = caps.can_set_fps
        canCreate = try c.decode(Bool.self, forKey: .canCreate)
        displayId = try c.decodeIfPresent(UInt32.self, forKey: .displayId)
        failedDisplayId = try c.decodeIfPresent(UInt32.self, forKey: .failedDisplayId)
        videoWidth = try c.decodeIfPresent(Int32.self, forKey: .videoWidth)
        videoHeight = try c.decodeIfPresent(Int32.self, forKey: .videoHeight)
        videoFps = try c.decodeIfPresent(Int32.self, forKey: .videoFps)
    }

    struct Topology {
        private var state = aurora_topology_t()
        private var deadline: ContinuousClock.Instant?
        private(set) var revision = UUID()
        var pollMilliseconds: Int {
            pending ? Int(AURORA_DISPLAY_POLL_MS) : Int(AURORA_INVENTORY_POLL_MS)
        }
        var pending: Bool { deadline.map { ContinuousClock().now < $0 } ?? false }

        mutating func begin(previous: UInt32?, displayOff: Bool) {
            revision = UUID()
            aurora_topology_begin(&state, previous ?? 0, displayOff)
            deadline = ContinuousClock().now + .milliseconds(Int(AURORA_TOPOLOGY_WINDOW_MS))
        }

        mutating func accept(_ inventory: inout DisplayInventory?, requestedAt revision: UUID) -> Bool {
            guard revision == self.revision else { return false }
            observe(&inventory)
            return true
        }

        private mutating func observe(_ inventory: inout DisplayInventory?) {
            guard state.display_off || pending else { return }
            let outputs = inventory?.displays.map(\.output) ?? []
            let result = outputs.withUnsafeBufferPointer {
                aurora_topology_observe(&state, inventory?.activeDisplayId ?? 0, inventory?.settled == true,
                                        inventory?.canSelect == true, $0.baseAddress, $0.count)
            }
            if result.borrowed {
                inventory?.displays[0].kind = "virtual"
                inventory?.displays[0].name = "Aurora Virtual Display"
            }
            if result.stable { deadline = nil }
        }
    }

    var active: Target? { displays.first { $0.ready && $0.id == activeDisplayId } }

    // Cancelling the observer cannot cancel a write already accepted by the host.
    // The host rejects select while the encoder still has a pending cadence.
    static func waitForSelection(from activeID: UInt32, to target: UInt32,
                                 read: (ContinuousClock.Instant) async -> DisplayInventory?) async -> Bool {
        let deadline = ContinuousClock().now + .seconds(5)
        while !Task.isCancelled, let snapshot = await read(deadline), !Task.isCancelled,
              ContinuousClock().now < deadline, snapshot.active?.id == activeID {
            if snapshot.pendingDisplayId == nil {
                return snapshot.settled && snapshot.displays.contains {
                    $0.id == target && $0.display(canSelect: snapshot.canSelect).selectable
                }
            }
            guard !snapshot.unconfirmed, snapshot.pendingDisplayId == activeID else { return false }
            do { try await Task.sleep(for: .milliseconds(Int(AURORA_DISPLAY_POLL_MS))) }
            catch { return false }
        }
        return false
    }

    func cadence(target: UInt32, fps: Int32) -> Command? {
        guard settled, aurora_preference_valid("fps", String(fps)), let width = videoWidth, let height = videoHeight,
              let actual = videoFps,
              aurora_cadence_available(canConfigure == true && canSetFps == true, active?.id ?? 0,
                                       target, width, height, width, height),
              aurora_video_format_valid(width, height, actual),
              aurora_video_format_valid(width, height, fps) else { return nil }
        return .cadence(target, width, height, fps)
    }

    struct Resize: Equatable, Sendable {
        let mode: HostResolutionMode
        let id: UInt32
        let width, height, fps: Int32
        let requiresWrite: Bool
        var chroma: VideoChroma? = nil
        var format: UInt32 = 0
        var previousFormat: UInt32 = 0
        var intent: VideoIntent?
        var restoring = false

        var rollback: Self? {
            guard !restoring, format != 0, previousFormat != 0,
                  let old = VideoChroma(rawValue: UInt32(aurora_video_format_chroma(previousFormat))) else { return nil }
            return Self(mode: mode, id: id, width: width, height: height, fps: fps, requiresWrite: true,
                        chroma: old, format: previousFormat, previousFormat: format, restoring: true)
        }
    }

    func formatChange(_ intent: VideoIntent, mode: HostResolutionMode, local: UInt32) -> Resize? {
        guard settled, canConfigure == true, let current = videoFormat, let advertised = videoFormats,
              let id = active?.id, let width = videoWidth, let height = videoHeight, let fps = videoFps,
              aurora_video_format_valid(width, height, fps),
              AuroraVideoCodec(format: Int32(current)) != nil else { return nil }
        let target = intent.pick(available: advertised & local, current: current)
        guard target != 0, target != current,
              let chroma = VideoChroma(rawValue: UInt32(aurora_video_format_chroma(target))) else { return nil }
        return Resize(mode: mode, id: id, width: width, height: height, fps: fps, requiresWrite: true,
                      chroma: chroma, format: target, previousFormat: current, intent: intent)
    }

    func av1Fallback(failed: UInt32, mode: HostResolutionMode, local: UInt32) -> Resize? {
        guard videoFormat == failed, AuroraVideoCodec(format: Int32(bitPattern: failed)) == .av1,
              let videoChroma else { return nil }
        let alternatives = local & ~AuroraVideoCodec.av1Mask
        let original = VideoIntent(hdr: aurora_video_format_hdr(failed), chroma: videoChroma, hdrLast: true)
        var plan = formatChange(original, mode: mode, local: alternatives) ??
            formatChange(VideoIntent(hdr: false, chroma: .c420, hdrLast: true), mode: mode, local: alternatives)
        plan?.intent = nil // Recovery never changes saved preferences.
        return plan
    }

    func chromaChange(_ target: VideoChroma, mode: HostResolutionMode, supports444: Bool) -> Resize? {
        guard settled, canConfigure == true, canConfigureChroma, let videoChroma, target != videoChroma,
              target == .c420 || supports444, let id = active?.id,
              let width = videoWidth, let height = videoHeight, let fps = videoFps,
              aurora_video_format_valid(width, height, fps) else { return nil }
        return Resize(mode: mode, id: id, width: width, height: height, fps: fps,
                      requiresWrite: true, chroma: target)
    }

    func resize(_ mode: HostResolutionMode) -> Resize? {
        guard settled, let screen = active, let w = Int32(exactly: screen.width),
              let h = Int32(exactly: screen.height), let actualW = videoWidth,
              let actualH = videoHeight, let fps = videoFps,
              aurora_video_format_valid(actualW, actualH, fps) else { return nil }
        let size = aurora_video_capture(w, h, mode.liveHeight)
        let change = actualW != size.width || actualH != size.height
        guard aurora_video_format_valid(size.width, size.height, fps),
              !change || canConfigure == true else { return nil }
        return Resize(mode: mode, id: screen.id, width: size.width, height: size.height, fps: fps, requiresWrite: change)
    }

    struct Flow {
        private var state = aurora_display_flow_t()
        private var format: (width: Int32, height: Int32)?
        private(set) var resize: Resize?
        private(set) var deadline: ContinuousClock.Instant?
        private(set) var pendingFps: Int32?
        private(set) var confirmedFps: Int32?
        var waitingForCadence: Bool { state.operation == UInt32(AURORA_CADENCE) }

        init(_ initial: Command, retiring: UInt32? = nil, interruptedFps: Int32? = nil) {
            switch initial {
            case .list: break
            case .select(let id):
                state.operation = UInt32(AURORA_SELECT)
                state.target = id
                if retiring == nil { pendingFps = interruptedFps }
            case .create: state.operation = UInt32(AURORA_CREATE)
            case .configure(let plan):
                resize = plan
                deadline = ContinuousClock().now + .seconds(20)
                state.operation = UInt32(AURORA_RESIZE)
                state.target = plan.id
                state.fps = plan.fps
            case .cadence(let id, let width, let height, let fps):
                format = (width, height)
                deadline = ContinuousClock().now + .seconds(5)
                pendingFps = fps
                state.operation = UInt32(AURORA_CADENCE)
                state.target = id
                state.fps = fps
            case .remove(let id): state.operation = UInt32(AURORA_REMOVE); state.target = id
            }
            state.retiring = retiring ?? 0
        }

        mutating func recordCreatedID(_ id: UInt32?) {
            if state.operation == UInt32(AURORA_CREATE), let id { state.target = id }
        }

        mutating func advance(_ reply: DisplayInventory?, chromaPresented: Bool = false) -> (aurora_display_step_t, Command) {
            confirmedFps = nil
            let rows = reply?.displays ?? []
            let affected = reply?.displayId ?? 0
            let target = state.target == 0 ? affected : state.target
            let row = rows.first { $0.id == target }
            // Physical dimensions and refreshRate do not describe the encoder.
            let matchesFormat = format.map {
                reply?.videoWidth == $0.width && reply?.videoHeight == $0.height
            } ?? true
            let update = aurora_display_update_t(
                active: reply?.unconfirmed == true ? 0 : (reply?.activeDisplayId ?? 0),
                pending: reply?.pendingDisplayId ?? 0,
                generation: reply?.switchGeneration ?? 0, affected: affected,
                has_frame: reply?.firstFrame != nil, settled: reply?.settled == true,
                present: row != nil, is_virtual: row?.kind == "virtual", ready: row?.ready == true,
                can_retire: rows.contains { $0.id == state.retiring && $0.kind == "virtual" && $0.removable },
                video_fps: matchesFormat ? (reply?.videoFps ?? 0) : 0)
            if let resize {
                let expired = deadline.map { ContinuousClock().now >= $0 } ?? false
                if expired || reply?.rejected == true {
                    self = Flow(.list)
                    return (aurora_display_step_t(delay_ms: Int32(AURORA_INVENTORY_POLL_MS), present: false,
                                                  remove: false, failed: true, busy: false), .list)
                }
                var step = aurora_resize_advance(&state, update, resize.width, resize.height,
                                                 reply?.videoWidth ?? 0, reply?.videoHeight ?? 0,
                                                 reply?.failedDisplayId ?? 0)
                if !step.busy {
                    // Matching dimensions do not prove a codec/depth handoff.
                    if resize.format != 0 && reply?.videoFormat != resize.format { step.failed = true }
                    if let target = resize.chroma, !chromaPresented || reply?.videoChroma != target ||
                        reply?.failedDisplayId == resize.id || reply?.videoFps != resize.fps {
                        step.failed = true
                    }
                    self = Flow(.list)
                }
                return (step, .list)
            }
            let wasCadence = waitingForCadence
            var step = aurora_display_advance(&state, update)
            let expired = deadline.map { ContinuousClock().now >= $0 } ?? false
            if pendingFps != nil && (reply?.failedDisplayId == target || expired) {
                self = Flow(.list)
                step = aurora_display_step_t(delay_ms: Int32(AURORA_INVENTORY_POLL_MS), present: false,
                                             remove: false, failed: true, busy: false)
                return (step, .list)
            }
            let next: Command = step.remove ? .remove(state.target) : .list
            guard !step.busy, let fps = pendingFps else { return (step, next) }
            pendingFps = nil
            deadline = nil
            format = nil
            guard !step.failed, let reply else { return (step, next) }
            if wasCadence {
                confirmedFps = fps
            } else {
                // Only a user select carries an interrupted intent. Its replacement
                // is a plain cadence, so finishing it cannot repeat the write.
                let command = reply.cadence(target: target, fps: fps)
                switch aurora_cadence_followup(fps, reply.videoFps ?? 0, command != nil) {
                case Int32(AURORA_FPS_CONFIRMED): confirmedFps = fps
                case Int32(AURORA_FPS_REQUEST):
                    if let command {
                        self = Flow(command)
                        return (step, command)
                    }
                default: break
                }
            }
            return (step, next)
        }
    }

    enum Command: Equatable, Sendable {
        case list, create, select(UInt32), remove(UInt32)
        case configure(Resize)
        case cadence(UInt32, Int32, Int32, Int32)

        func requestFields() -> (path: String, query: String, legacy: String)? {
            var request = aurora_display_query_t()
            let valid: Bool
            switch self {
            case .list: valid = aurora_display_query_build("list", 0, 0, 0, 0, &request)
            case .create: valid = aurora_display_query_build("create", UInt32.random(in: 1...UInt32.max), 0, 0, 0, &request)
            case .select(let id): valid = aurora_display_query_build("select", id, 0, 0, 0, &request)
            case .remove(let id): valid = aurora_display_query_build("remove", id, 0, 0, 0, &request)
            case .configure(let plan):
                guard plan.requiresWrite else { return nil }
                guard plan.format == 0 || plan.chroma != nil else { return nil }
                valid = aurora_display_query_build_format("configure", plan.id, plan.width, plan.height,
                    plan.fps, plan.chroma?.rawValue ?? 0, plan.format, &request)
            case .cadence(let id, let w, let h, let fps):
                valid = aurora_display_query_build("cadence", id, w, h, fps, &request)
            }
            guard valid, let path = request.path, let legacy = request.legacy_query else { return nil }
            let query = withUnsafeBytes(of: request.query) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
            return (String(cString: path), query, String(cString: legacy))
        }
    }

    static func parse(_ bytes: Data) -> DisplayInventory? {
        try? JSONDecoder().decode(Self.self, from: bytes)
    }

    static func request(_ operation: Command, host: String, certificate: String,
                        deadline: ContinuousClock.Instant? = nil) async -> DisplayInventory? {
        @Sendable func send() async -> DisplayInventory? {
            let result = await AuroraProtocolService.sendDisplayQuery(host: host, certificate: certificate, command: operation)
            if case .configure = operation { return result }
            return result?.rejected == true ? nil : result
        }
        guard let deadline else {
            return await send()
        }
        guard !Task.isCancelled, ContinuousClock().now < deadline else { return nil }
        return await withTaskGroup(of: DisplayInventory?.self) { group in
            group.addTask {
                await send()
            }
            group.addTask {
                try? await Task.sleep(until: deadline, clock: ContinuousClock())
                return nil
            }
            defer { group.cancelAll() }
            return await group.next() ?? nil
        }
    }
}
