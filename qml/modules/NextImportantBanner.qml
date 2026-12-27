import QtQuick
import QtQuick.Layouts
import POSE
import POSE.App 1.0

// 首页（「今天」页）顶部的「下一个重要日子」提示条。
// 只有 ImportantDates.hasNext 为真（存在今天或之后的重要时间节点）才 visible；
// 否则 Main 里 visible=false，布局与没有这个功能时完全一致（不占位、不显示占位文案）。
Rectangle {
    id: root

    implicitHeight: 54
    radius: 16
    color: Theme.surface
    border.width: 1
    border.color: "#EEE9DF"

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 16
        anchors.rightMargin: 18
        spacing: 10

        Rectangle {
            width: 30
            height: 30
            radius: 9
            color: Theme.accentSoft
            Layout.alignment: Qt.AlignVCenter

            Text {
                anchors.centerIn: parent
                text: "▦"
                color: Theme.accent
                font.pixelSize: 15
                font.weight: Font.DemiBold
            }
        }

        Text {
            text: "下一个重要日子"
            color: Theme.inkFaint
            font.pixelSize: 12
            font.weight: Font.DemiBold
            Layout.alignment: Qt.AlignVCenter
        }

        Text {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            text: ImportantDates.nextDateText + " · " + ImportantDates.nextTitle
            // 用户自己起的名字是纯文本（防止 <b> 等被当 HTML）。
            textFormat: Text.PlainText
            color: Theme.ink
            font.pixelSize: 15
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            maximumLineCount: 1
        }

        Text {
            text: ImportantDates.nextCountdownText
            color: Theme.accent
            font.pixelSize: 13
            font.weight: Font.DemiBold
            Layout.alignment: Qt.AlignVCenter
        }
    }
}
