// SPDX-License-Identifier: GPL-3.0-only
import Foundation

struct StreamClipboardTarget: Equatable {
    let epoch: UUID
    let accountEpoch: UUID
    let preference: String
    let host: String
    let pin: String

    static func key(account: AccountProfile, device: String) -> String {
        CompanionInventory.key(account) + ".clipboard." + Data(device.utf8).base64EncodedString()
    }
}

@MainActor
protocol StreamPasteboard: AnyObject {
    var revision: Int { get }
    func write(_ text: String)
}

#if os(iOS)
import UIKit

@MainActor
final class PhonePasteboard: StreamPasteboard {
    private let board = UIPasteboard.general
    var revision: Int { board.changeCount }

    func write(_ text: String) {
        board.setItems([["public.utf8-plain-text": text]], options: [.localOnly: true])
    }
}
#endif

enum StreamClipboard {
    static func plainTypes(_ types: [String]) -> Bool {
        let allowed = ["public.plain-text", "public.utf8-plain-text", "public.utf16-plain-text",
                       "public.utf16-external-plain-text", "public.text"]
        return !types.isEmpty && types.allSatisfy { allowed.contains($0) }
    }
}
