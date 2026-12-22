// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class StreamGamepadTests: XCTestCase {
    func testMoonlightMapping() {
        XCTAssertEqual(StreamPad.Button.allCases.map { $0.rawValue },
                       [1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 4096, 8192, 16384, 32768])
        XCTAssertEqual([-2, -0.04, 0, 0.5, 1].map(StreamPad.axis), [-32767, 0, 0, 16384, 32767])
        XCTAssertEqual([-1, 0, 0.5, 2].map(StreamPad.trigger), [0, 0, 128, 255])
    }

    func testSourcesReleaseIndependently() {
        let physical = StreamPad(flags: 0x1001, lt: 128, lx: 300, ly: -400, rx: 600)
        let touch = StreamPad(flags: 0x3000, lt: 255, ly: 500)
        XCTAssertEqual(physical.combined(with: touch), StreamPad(flags: 0x3001, lt: 255, ly: 500, rx: 600))
        XCTAssertEqual(physical.combined(with: StreamPad()), physical)
        XCTAssertEqual(StreamPad().combined(with: touch), touch)
    }

    func testTriggerNoiseDoesNotBlockNewButton() {
        let state = StreamPad(flags: StreamPad.Button.a.rawValue, rt: 1)
        XCTAssertEqual(state.combined(with: StreamPad()).flags, 0x1000)
    }
}
