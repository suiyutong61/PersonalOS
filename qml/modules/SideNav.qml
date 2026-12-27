import QtQuick
import QtQuick.Layouts
import POSE

// 左侧导航模块（参照 PersonOS 侧边栏：品牌块 → 分组标题 → 导航项）。
// v0.4 只有「任务」一个模块；以后加模块只需往 items 里加一项，并把 activeKey 切过去。
// 这里只发 itemClicked(key)，不直接改业务状态。
Rectangle {
    id: root

    property var items: [
        { key: "tasks", glyph: "✓", label: "任务" }
    ]
    property string activeKey: "tasks"
    property string footerTitle: ""
    property string footerSubtitle: ""
    signal itemClicked(string key)

    radius: Theme.radiusCard
    color: Theme.surface
    border.width: 1
    border.color: "#EEE9DF"

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 0

        // 品牌
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Item {
                Layout.preferredWidth: 34
                Layout.preferredHeight: 34
                Layout.minimumWidth: 34
                Layout.maximumWidth: 34
                Image {
                    anchors.fill: parent
                    source: "qrc:/branding/pose-icon-256.png"
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    mipmap: true
                }
            }
            ColumnLayout {
                spacing: 1
                Text {
                    text: "POSE"
                    color: Theme.ink
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    font.letterSpacing: 1.8
                }
                Text {
                    text: "个人执行"
                    color: Theme.inkSoft
                    font.pixelSize: 11
                }
            }
            Item { Layout.fillWidth: true }
        }

        Item { Layout.preferredHeight: 26 }

        // 分组标题 + 导航项（数据驱动，后续模块直接加在 items）
        Text {
            text: "工作台"
            color: Theme.inkFaint
            font.pixelSize: 10
            font.weight: Font.DemiBold
            font.letterSpacing: 1.4
            Layout.leftMargin: 8
            Layout.bottomMargin: 6
        }
        Repeater {
            model: root.items
            delegate: SideNavItem {
                Layout.fillWidth: true
                glyph: modelData.glyph
                text: modelData.label
                active: modelData.key === root.activeKey
                onClicked: root.itemClicked(modelData.key)
            }
        }

        Item { Layout.fillHeight: true }

        // 底部说明：当前模块的一句话定位
        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: Theme.line
            opacity: 0.8
            Layout.bottomMargin: 11
        }
        // 左下角提示两行：按用户要求比原来的 11px 调大约 15%（取整 13px）。
        Text {
            text: root.footerTitle
            color: Theme.inkSoft
            font.pixelSize: 13
            Layout.leftMargin: 8
        }
        Text {
            text: root.footerSubtitle
            color: Theme.inkFaint
            font.pixelSize: 13
            Layout.leftMargin: 8
            Layout.topMargin: 3
        }
    }
}
