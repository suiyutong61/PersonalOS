import QtQuick
import POSE

// 侧边导航项：选中态（淡绿底 + 左侧强调条）+ 悬停态。
// 只负责外观与点击信号；具体切到哪个模块由 SideNav / Main 决定，方便以后加模块。
Rectangle {
    id: root

    property string glyph: ""
    property string text: ""
    property bool active: false
    signal clicked()

    implicitHeight: 38
    radius: 8
    // 悬停底色用不透明的暖灰；未悬停用「同 RGB 的 0 透明」而不是 "transparent"。
    // "transparent" 是 #00000000（黑色、0 透明），ColorAnimation 会按 RGBA 在
    // 黑 → 米白之间插值，动画中段就闪出一条深灰底（约 #BBB9B4），这是实际踩过的坑。
    readonly property color hoverFill: "#F0EDE4"
    color: root.active ? Theme.accentSoft
                       : (mouse.containsMouse ? root.hoverFill : "#00F0EDE4")
    Behavior on color { ColorAnimation { duration: 100 } }

    Rectangle {
        visible: root.active
        width: 3
        height: 18
        radius: 2
        color: Theme.accent
        anchors.left: parent.left
        anchors.leftMargin: 4
        anchors.verticalCenter: parent.verticalCenter
    }

    Row {
        anchors.left: parent.left
        anchors.leftMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        spacing: 9

        Text {
            text: root.glyph
            color: root.active ? Theme.accent : Theme.inkSoft
            font.pixelSize: 14
            font.weight: Font.DemiBold
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            text: root.text
            color: root.active ? Theme.accent : Theme.ink
            font.pixelSize: 14
            font.weight: root.active ? Font.DemiBold : Font.Normal
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
