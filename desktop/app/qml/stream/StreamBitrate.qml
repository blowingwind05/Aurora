// SPDX-License-Identifier: GPL-3.0-only
import QtQuick 2.15
import QtQuick.Controls 2.15
import "../common" as Aurora

Column {
    id: field
    property var setting: null
    property int liveLimit: 0
    readonly property bool hasValue: setting !== null && Number.isFinite(setting.value)
    readonly property bool hasRange: hasValue && setting.maximum > setting.minimum && setting.step > 0
    property bool busy: false
    property string error
    readonly property int displayed: draft >= 0 ? draft : hasValue ? setting.value : 0
    property int draft: -1
    signal requested(int kbps)
    spacing: 3

    Item {
        width: parent.width
        height: title.implicitHeight
        StreamText {
            id: title
            text: qsTr("视频码率")
        }
        StreamText {
            anchors.right: parent.right
            text: field.hasValue ? qsTr("%1 Mbps").arg((field.displayed / 1000).toLocaleString(Qt.locale(), "g", 6))
                                 : qsTr("不可用")
            color: Aurora.AuroraTheme.muted
            font.pixelSize: 12
        }
    }

    StreamSlider {
        id: slider
        objectName: "bitrateSlider"
        Accessible.description: field.busy ? qsTr("等待确认") : field.error
        width: parent.width
        visible: field.hasRange
        enabled: !field.busy && visible && field.setting.writable === true
        from: field.hasRange ? field.setting.minimum : 0
        to: field.hasRange ? field.setting.maximum : 1
        stepSize: field.hasRange ? field.setting.step : 1
        snapMode: Slider.SnapAlways
        value: field.displayed
        Accessible.name: title.text

        function commit() {
            if (field.draft < 0)
                return
            const submitted = field.draft
            if (enabled && submitted !== field.setting.value)
                field.requested(submitted)
            field.draft = -1
            value = Qt.binding(function() { return field.displayed })
        }

        onMoved: {
            field.draft = Math.round(value)
            if (!pressed) commit()
        }
        onPressedChanged: if (!pressed) commit()
    }

    StreamText {
        objectName: "bitrateError"
        width: parent.width
        visible: text.length > 0
        text: field.error
        wrapMode: Text.Wrap
        color: Aurora.AuroraTheme.danger
        font.pixelSize: 11
    }

    StreamText {
        width: parent.width
        visible: field.hasRange && field.liveLimit > 0
        text: qsTr("本次会话最高可即时调至 %1 Mbps").arg((field.liveLimit / 1000).toLocaleString(Qt.locale(), "g", 6))
        color: Aurora.AuroraTheme.muted
        font.pixelSize: 11
    }
}
