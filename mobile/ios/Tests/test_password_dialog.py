# SPDX-License-Identifier: GPL-3.0-only
"""Source checks for the iOS dialog on hosts without SwiftUI."""
from pathlib import Path
import unittest

UI = Path(__file__).resolve().parents[1] / "Sources/AuroraMobileKit/UI"
HOME = (UI / "AuroraHomeSheet.swift").read_text(encoding="utf8")
EDITOR = HOME.split("private struct UnlockPasswordEditor: View {")[1].split("private extension")[0]
DIALOG = (UI / "AuroraCenteredDialog.swift").read_text(encoding="utf8")


class PasswordDialogTests(unittest.TestCase):
    def test_entry_points(self):
        self.assertIn("passwordLayout: unlockOpen || kind == .unlockPassword", HOME)
        self.assertIn("inStream: true, enableOnSave: store.unlockEnableOnSave", HOME)
        self.assertRegex(EDITOR, r'if !inStream \{\s+Toggle\("锁屏时自动解锁"')
        self.assertLess(EDITOR.index("Toggle("), EDITOR.index("SecureField("))
        for extra in ("device.name", "取消", 'Text("解锁密码")', "已保存密码。"):
            self.assertNotIn(extra, EDITOR)

    def test_actions(self):
        clear = EDITOR.index('Text("清除密码")')
        save = EDITOR.index('PrimaryModalButton(title: "保存"')
        self.assertIn("if saved {", EDITOR[:clear])
        self.assertIn("AuroraPalette.dangerText", EDITOR[clear:save])
        self.assertIn("Spacer(minLength: 0)", EDITOR[clear:save])
        self.assertNotIn(".background", EDITOR[clear:save])
        self.assertNotIn("DangerModalButton", EDITOR)

    def test_keyboard_and_insets(self):
        body = DIALOG.split("private func passwordDialog")[1].split("private var standardDialog")[0]
        self.assertIn("ScrollView {", body)
        self.assertEqual(body.count("content()"), 1)
        self.assertNotIn("ViewThatFits", body)
        self.assertIn("min(passwordHeight, limit)", body)
        self.assertIn(".padding(.horizontal, 20)", body)
        self.assertIn("RoundedRectangle(cornerRadius: 10)", EDITOR)
        self.assertRegex(DIALOG, r"if !passwordLayout \{\s+Capsule\(")
        self.assertNotIn("addressesOpen || unlockOpen", HOME)

    def test_secure_defaults(self):
        for guard in ('revealed = false', 'SecureField(placeholder, text: $password)',
                      '.autocorrectionDisabled()', '.textInputAutocapitalization(.never)',
                      '.onDisappear { password = "" }', 'expectedKey: key, enable: enabled'):
            self.assertIn(guard, EDITOR)


if __name__ == "__main__":
    unittest.main()
