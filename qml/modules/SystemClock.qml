import QtQuick
import POSE

// 右下角实时系统时间模块：HH:mm / yyyy/MM/dd 两行。
// 普通启动读系统本地时间；dateOverride 仅供 --today 开发模拟时让日期与任务单一致。
Item {
    id: root

    property string dateOverride: ""
    property string clockTime: ""
    property string clockDate: ""

    implicitWidth: 84
    implicitHeight: 38

    function updateClock() {
        const now = new Date()
        root.clockTime = Qt.formatTime(now, "HH:mm")
        root.clockDate = root.dateOverride.length > 0
                ? root.dateOverride : Qt.formatDate(now, "yyyy/MM/dd")
    }

    Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: root.updateClock()
    }
    Component.onCompleted: root.updateClock()

    Column {
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        spacing: 1

        Text {
            anchors.right: parent.right
            text: root.clockTime
            color: Theme.inkSoft
            font.pixelSize: 18
            font.weight: Font.DemiBold
            font.letterSpacing: 0.3
        }
        Text {
            anchors.right: parent.right
            text: root.clockDate
            color: Theme.inkSoft
            font.pixelSize: 13
            font.letterSpacing: 0.2
        }
    }

    onDateOverrideChanged: root.updateClock()
}
