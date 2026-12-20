// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtTest 1.2
import "../../desktop/app/qml/pages" as Pages

TestCase {
    name: "AboutHeader"
    visible: true
    when: windowShown
    width: 900
    height: 500

    Pages.MorePage {
        id: page
        height: parent.height
        versionLabel: "版本 0.8.0"
    }

    function test_centered_data() {
        return [{tag: "desktop", width: 800, compact: false},
                {tag: "compact", width: 400, compact: true},
                {tag: "wrapped", width: 360, compact: true}]
    }

    function test_centered(data) {
        page.versionLabel = data.tag === "wrapped" ? "版本 0.8.0 " + "Aurora ".repeat(14) : "版本 0.8.0"
        page.width = data.width
        page.compact = data.compact
        const logo = findChild(page, "moreBrand")
        const version = findChild(page, "moreVersion")
        verify(logo && version)
        const label = version.parent
        tryCompare(logo, "width", data.compact ? 48 : 56)
        tryCompare(logo, "height", logo.width)
        tryCompare(label, "x", logo.x + logo.width + 12)
        tryVerify(() => label.width > 0 && label.height > 0)
        tryVerify(() => Math.abs(logo.y + logo.height / 2 - label.y - label.height / 2) <= 0.5)
        if (data.tag === "wrapped")
            tryVerify(() => label.height > logo.height)
    }

    function test_feedbackInsets_data() { return test_centered_data() }

    function test_feedbackInsets(data) {
        page.width = data.width
        page.compact = data.compact
        page.feedbackAddress = "feedback@example.com"
        page.section = "feedback"
        const viewport = findChild(page, "moreScroll")
        verify(viewport)
        const mail = findChild(page, "moreMail")
        tryVerify(() => Math.abs(mail.mapToItem(viewport, 0, 0).x - page.inset) <= 0.5)
        verify(viewport.width === page.width)
        for (const id of ["moreMail", "moreIssues"]) {
            const card = findChild(page, id)
            verify(card)
            const inset = data.compact ? 10 : 14
            tryCompare(card.contentItem, "x", inset)
            tryCompare(card.contentItem, "width", card.width - 2 * inset)
        }
        page.section = "about"
    }
}
