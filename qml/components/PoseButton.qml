import QtQuick
import POSE

// 极简按钮：primary（实心强调）/ soft（描边）/ text（纯文字）。
// 仅在需要时出现；主画面只放一个 primary「做完了」。
Rectangle {
    id: root
    property string text: ""
    property string variant: "primary"
    // 文字颜色：默认按 variant；删除按钮可传 Theme.danger。
    property color foreground: root.variant === "primary" ? "#FFFFFF" : Theme.accent
    signal clicked()

    implicitWidth: label.implicitWidth + (variant === "text" ? 16 : (variant === "primary" ? 36 : 26))
    implicitHeight: variant === "primary" ? 38 : 32
    radius: variant === "primary" ? 10 : 8
    opacity: enabled ? 1 : 0.45

    // 悬停动画的起点/终点必须同 RGB：默认态用「同色 0 透明」，不能写 "transparent"
    // （#00000000 是黑色，ColorAnimation 从黑插值到浅色会先闪一下深灰）。
    color: {
        if (variant === "primary")
            return (mouse.pressed || mouse.containsMouse) ? Theme.accentHover : Theme.accent
        if (variant === "soft")
            return mouse.containsMouse ? Theme.accentTint : "#00F2F7F4"
        return mouse.containsMouse ? Theme.accentSoft : "#00E7F0EC"
    }
    border.width: variant === "soft" ? 1 : 0
    border.color: Theme.line

    Behavior on color { ColorAnimation { duration: 100 } }
    Behavior on scale { NumberAnimation { duration: 90 } }
    scale: mouse.pressed ? 0.97 : 1.0

    Text {
        id: label
        anchors.centerIn: parent
        text: root.text
        color: root.foreground
        font.pixelSize: root.variant === "primary" ? 14 : 13
        font.weight: root.variant === "primary" ? Font.DemiBold : Font.Medium
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        enabled: root.enabled
        cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: root.clicked()
    }
}
