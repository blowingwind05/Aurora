// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15

QtObject {
    id: notice

    property string message
    property bool active: true
    property bool persistent: false
    property var revision: 0
    readonly property bool inProgress: /^(正在|检查中)/.test(message)
    readonly property string text: active && (persistent || inProgress || expiry.running) ? message : ""

    function update() {
        if (active && message.length && !inProgress && !persistent)
            expiry.restart()
        else
            expiry.stop()
    }

    onMessageChanged: update()
    onInProgressChanged: update()
    onPersistentChanged: update()
    onRevisionChanged: update()
    onActiveChanged: if (!active) expiry.stop()
    Component.onCompleted: update()

    property Timer expiry: Timer {
        interval: 4500
    }
}
