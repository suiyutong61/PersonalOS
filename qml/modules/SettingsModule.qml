import QtQuick
import QtQuick.Layouts
import POSE
import POSE.App 1.0

// 「设置」模块：整窗白底设置页，版式参照截图——
// 左侧「设置」+ 导航列表（← 返回任务 / 通用设置 / 模型 / 记忆管理 / 归档目标 / 关于，返回与分组项并列排第一）；
// 右上「打开配置文件」；右侧按分组切换内容，默认停在「模型」。
// 返回只发 closed()，由 Main 决定回到哪个模块；本模块不直接改主壳体状态。
Rectangle {
    id: root

    property string section: "models"
    signal closed()

    Component.onCompleted: {
        if (typeof initialSection !== "undefined" && initialSection.length > 0)
            root.section = initialSection
    }

    // 键盘也能回：Esc 等价于点「← 返回任务」。
    Shortcut {
        sequences: ["Esc"]
        onActivated: root.closed()
    }

    color: Theme.surface

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // ── 左侧设置导航 ──────────────────────────────────────────────
        Rectangle {
            Layout.preferredWidth: 244
            Layout.fillHeight: true
            color: "#F8F5EE"

            ColumnLayout {
                anchors.fill: parent
                anchors.leftMargin: 24
                anchors.rightMargin: 20
                anchors.topMargin: 22
                spacing: 0

                Text {
                    text: "设置"
                    color: Theme.ink
                    font.pixelSize: 22
                    font.weight: Font.DemiBold
                }
                Item { Layout.preferredHeight: 26 }

                // 返回不画成无文字的 ×：与其他三项并列排第一，文字写明去向。
                SideNavItem {
                    Layout.fillWidth: true
                    glyph: "←"
                    text: "返回任务"
                    onClicked: root.closed()
                }

                Repeater {
                    model: [
                        { key: "general", glyph: "≡", label: "通用设置" },
                        { key: "models", glyph: "◈", label: "模型" },
                        { key: "memory", glyph: "❖", label: "记忆管理" },
                        { key: "archive", glyph: "▤", label: "归档目标" },
                        { key: "about", glyph: "ⓘ", label: "关于" }
                    ]
                    SideNavItem {
                        Layout.fillWidth: true
                        glyph: modelData.glyph
                        text: modelData.label
                        active: root.section === modelData.key
                        onClicked: {
                            root.section = modelData.key
                            if (modelData.key === "models")
                                Settings.refresh()
                            if (modelData.key === "memory") {
                                Memories.refresh()
                                Goals.refresh()
                            }
                            if (modelData.key === "archive")
                                Goals.refresh()
                        }
                    }
                }

                Item { Layout.fillHeight: true }
            }
        }

        Rectangle {
            Layout.fillWidth: false
            Layout.preferredWidth: 1
            Layout.fillHeight: true
            color: Theme.line
            opacity: 0.55
        }

        // ── 右侧内容 ─────────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 36
            Layout.rightMargin: 32
            Layout.topMargin: 18
            Layout.bottomMargin: 24
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                PoseButton {
                    text: "打开配置文件"
                    variant: "soft"
                    Layout.alignment: Qt.AlignVCenter
                    onClicked: Settings.openConfigFile()
                }
            }

            Item { Layout.preferredHeight: 8 }

            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: root.section === "general" ? 0
                              : (root.section === "memory" ? 2
                              : (root.section === "archive" ? 3
                              : (root.section === "about" ? 4 : 1)))

                GeneralPage {}
                ModelsPage {}
                MemoryAdminPage {}
                ArchivedGoalsPage {}
                AboutPage {}
            }
        }
    }
}
