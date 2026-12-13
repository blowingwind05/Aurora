// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15

QtObject {
    id: notice

    property string message
    property bool active: true
    property var revision: 0
    readonly property string text: active && expiry.running ? message : ""

    function update() {
        if (active && message.length)
            expiry.restart()
        else
            expiry.stop()
    }

    onMessageChanged: update()
    onRevisionChanged: update()
    onActiveChanged: if (!active) expiry.stop()
    Component.onCompleted: update()

    property Timer expiry: Timer {
        interval: 4500
    }
}
