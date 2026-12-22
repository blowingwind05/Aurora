// SPDX-License-Identifier: GPL-3.0-only
import Foundation
#if os(iOS)
import GameController
#endif

// Limelight.h controller flags. GameController already reports positive Y up.
struct StreamPad: Equatable {
    enum Button: Int32, CaseIterable {
        case up = 0x0001, down = 0x0002, left = 0x0004, right = 0x0008
        case menu = 0x0010, options = 0x0020, leftClick = 0x0040, rightClick = 0x0080
        case lb = 0x0100, rb = 0x0200, home = 0x0400
        case a = 0x1000, b = 0x2000, x = 0x4000, y = 0x8000
    }

    var flags: Int32 = 0
    var lt: UInt8 = 0, rt: UInt8 = 0
    var lx: Int16 = 0, ly: Int16 = 0, rx: Int16 = 0, ry: Int16 = 0

    static func axis(_ value: Float) -> Int16 {
        guard value.isFinite, abs(value) > 0.08 else { return 0 }
        return Int16((max(-1, min(1, value)) * 32767).rounded())
    }

    static func trigger(_ value: Float) -> UInt8 {
        guard value.isFinite else { return 0 }
        return UInt8((max(0, min(1, value)) * 255).rounded())
    }

    // The touch overlay has only a left stick. Keep both axes from one source.
    func combined(with touch: StreamPad) -> StreamPad {
        var result = self
        result.flags |= touch.flags
        result.lt = max(lt, touch.lt)
        result.rt = max(rt, touch.rt)
        if touch.lx != 0 || touch.ly != 0 {
            result.lx = touch.lx
            result.ly = touch.ly
        }
        if touch.rx != 0 || touch.ry != 0 {
            result.rx = touch.rx
            result.ry = touch.ry
        }
        return result
    }
}

#if os(iOS)
private extension StreamPad {
    init(_ pad: GCExtendedGamepad) {
        self.init()
        let buttons: [(Button, GCControllerButtonInput?)] = [
            (.up, pad.dpad.up), (.down, pad.dpad.down), (.left, pad.dpad.left), (.right, pad.dpad.right),
            (.menu, pad.buttonMenu), (.options, pad.buttonOptions), (.home, pad.buttonHome),
            (.leftClick, pad.leftThumbstickButton), (.rightClick, pad.rightThumbstickButton),
            (.lb, pad.leftShoulder), (.rb, pad.rightShoulder),
            (.a, pad.buttonA), (.b, pad.buttonB), (.x, pad.buttonX), (.y, pad.buttonY)
        ]
        for (button, input) in buttons where input?.isPressed == true { flags |= button.rawValue }
        lt = Self.trigger(pad.leftTrigger.value)
        rt = Self.trigger(pad.rightTrigger.value)
        lx = Self.axis(pad.leftThumbstick.xAxis.value)
        ly = Self.axis(pad.leftThumbstick.yAxis.value)
        rx = Self.axis(pad.rightThumbstick.xAxis.value)
        ry = Self.axis(pad.rightThumbstick.yAxis.value)
    }
}

@MainActor
final class StreamController: NSObject {
    private var controller: GCController?
    private var generation = 0
    private let receive: (StreamPad) -> Void

    init(receive: @escaping (StreamPad) -> Void) {
        self.receive = receive
        super.init()
        let center = NotificationCenter.default
        center.addObserver(self, selector: #selector(changed(_:)), name: .GCControllerDidConnect, object: nil)
        center.addObserver(self, selector: #selector(changed(_:)), name: .GCControllerDidDisconnect, object: nil)
        selectController()
    }

    func stop() {
        NotificationCenter.default.removeObserver(self)
        generation += 1
        controller?.extendedGamepad?.valueChangedHandler = nil
        controller = nil
    }

    @objc private func changed(_ note: Notification) {
        if note.name == .GCControllerDidDisconnect, let removed = note.object as? GCController {
            guard controller === removed else { return }
            generation += 1
            controller?.extendedGamepad?.valueChangedHandler = nil
            controller = nil
            receive(StreamPad())
            selectController(excluding: removed)
        } else {
            selectController()
        }
    }

    private func selectController(excluding removed: GCController? = nil) {
        guard controller == nil,
              let device = GCController.controllers().first(where: { $0 !== removed && $0.extendedGamepad != nil }),
              let profile = device.extendedGamepad else { return }
        controller = device
        device.handlerQueue = .main
        let token = generation
        profile.valueChangedHandler = { [weak self] pad, _ in
            let state = StreamPad(pad)
            MainActor.assumeIsolated {
                guard let self, self.generation == token else { return }
                self.receive(state)
            }
        }
    }
}
#endif
