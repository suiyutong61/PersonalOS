pragma Singleton

import QtQuick

// POSE 的视觉令牌：暖纸色 + 墨色 + 一个克制的松绿强调色。
// 没有深色模式、主题设置：v0 只把「三日任务单」这一个画面做好。
QtObject {
    readonly property color bgTop: "#F8F6F0"
    readonly property color bgBottom: "#F0EDE4"
    readonly property color surface: "#FFFDF9"
    readonly property color ink: "#1E211D"
    readonly property color inkSoft: "#64675E"
    readonly property color inkFaint: "#9B9C91"
    readonly property color line: "#E9E5DB"
    readonly property color lineSoft: "#F1EEE6"
    readonly property color accent: "#1F6B55"
    readonly property color accentHover: "#175443"
    readonly property color accentTint: "#F2F7F4"
    readonly property color accentSoft: "#E7F0EC"
    readonly property color danger: "#A34737"

    readonly property int contentWidth: 680
    readonly property int sidebarWidth: 196
    readonly property int radiusCard: 18
    readonly property int radiusRow: 12
    readonly property int radiusSmall: 10
}
