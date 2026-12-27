import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// 一个模型提供商的卡片：默认展示 名称 + 状态点 + 编辑/删除；
// 进入编辑时在同一张卡里展开表单（名称 / API 地址 / 模型 / API Key + 测试连接 / 保存 / 取消）。
// 版式参照设置页截图：圆角描边行卡片，已配置显示绿点，未配置显示红点 + “未配置 API 密钥”。
Rectangle {
    id: root

    property var provider: ({})
    property bool isNew: false
    property bool editing: false

    readonly property string providerId: root.isNew ? "__new__" : (root.provider.id || "")
    readonly property bool configured: root.isNew ? false : !!root.provider.configured
    readonly property bool builtin: root.isNew ? false : !!root.provider.builtin
    property bool confirmDelete: false

    onProviderChanged: root.confirmDelete = false

    implicitHeight: root.editing ? editColumn.implicitHeight + 36 : 66
    radius: 14
    color: Theme.surface
    border.width: 1
    border.color: root.editing ? Qt.alpha(Theme.accent, 0.5) : "#E7E1D5"
    Behavior on border.color { ColorAnimation { duration: 100 } }

    // 进入编辑时把视图模型里的当前值装进输入框；之后输入直接回写视图模型。
    function loadFromSettings() {
        nameInput.text = Settings.editingName
        urlInput.text = Settings.editingBaseUrl
        modelInput.text = Settings.editingModel
        keyInput.text = Settings.editingKey
    }
    onEditingChanged: {
        if (root.editing)
            root.loadFromSettings()
        else
            root.confirmDelete = false
    }
    Component.onCompleted: {
        if (root.editing)
            root.loadFromSettings()
    }

    // ── 展示态 ─────────────────────────────────────────────────────────
    RowLayout {
        visible: !root.editing
        anchors.fill: parent
        anchors.leftMargin: 20
        anchors.rightMargin: 12
        spacing: 9

        Text {
            text: root.isNew ? "新模型提供商" : root.provider.name
            textFormat: Text.PlainText
            color: Theme.ink
            font.pixelSize: 15
            font.weight: Font.DemiBold
            Layout.alignment: Qt.AlignVCenter
        }

        // 状态点：已配置 = 绿；未配置 = 红 + 一行说明（与截图一致）
        Rectangle {
            Layout.preferredWidth: 7
            Layout.preferredHeight: 7
            radius: 3.5
            Layout.alignment: Qt.AlignVCenter
            color: root.configured ? "#2E9D63" : "#D24B3E"
        }
        Text {
            visible: !root.configured
            text: "未配置 API 密钥"
            color: "#D24B3E"
            font.pixelSize: 13
            Layout.alignment: Qt.AlignVCenter
        }
        // 已配置的提供商：标出“当前使用”（日报生成会用它）；其它已配置项可一键切换。
        Rectangle {
            visible: root.configured && !!root.provider.active
            Layout.preferredWidth: activeLabel.implicitWidth + 14
            Layout.preferredHeight: 22
            radius: 11
            color: Theme.accentSoft
            Layout.alignment: Qt.AlignVCenter
            Text {
                id: activeLabel
                anchors.centerIn: parent
                text: "当前使用"
                color: Theme.accent
                font.pixelSize: 11
                font.weight: Font.DemiBold
            }
        }
        PoseButton {
            visible: root.configured && !root.provider.active
            text: "设为当前"
            variant: "text"
            Layout.alignment: Qt.AlignVCenter
            onClicked: Settings.setActiveProvider(root.providerId)
        }

        Item { Layout.fillWidth: true }

        PoseButton {
            text: "编辑"
            variant: "soft"
            Layout.alignment: Qt.AlignVCenter
            onClicked: {
                root.confirmDelete = false
                Settings.beginEdit(root.providerId)
            }
        }
        PoseButton {
            text: root.confirmDelete ? "确认删除" : "删除"
            variant: "text"
            foreground: Theme.danger
            Layout.alignment: Qt.AlignVCenter
            onClicked: {
                if (!root.confirmDelete) {
                    root.confirmDelete = true
                } else {
                    root.confirmDelete = false
                    Settings.removeProvider(root.providerId)
                }
            }
        }
    }

    // ── 编辑态 ─────────────────────────────────────────────────────────
    ColumnLayout {
        id: editColumn
        visible: root.editing
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: 20
        anchors.rightMargin: 20
        anchors.topMargin: 18
        spacing: 11

        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            ColumnLayout {
                Layout.fillWidth: true
                Layout.preferredWidth: 230
                spacing: 5
                Text { text: "名称"; color: Theme.inkSoft; font.pixelSize: 12 }
                SettingsInput {
                    id: nameInput
                    Layout.fillWidth: true
                    placeholder: "例如 DeepSeek API"
                    onEdited: {
                        Settings.editingName = text
                        Settings.resetTest()
                    }
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.preferredWidth: 420
                spacing: 5
                Text { text: "API 地址（OpenAI 兼容）"; color: Theme.inkSoft; font.pixelSize: 12 }
                SettingsInput {
                    id: urlInput
                    Layout.fillWidth: true
                    placeholder: "https://api.example.com/v1"
                    onEdited: {
                        Settings.editingBaseUrl = text
                        Settings.resetTest()
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            ColumnLayout {
                Layout.fillWidth: true
                Layout.preferredWidth: 230
                spacing: 5
                Text { text: "模型"; color: Theme.inkSoft; font.pixelSize: 12 }
                SettingsInput {
                    id: modelInput
                    objectName: "providerModelInput"
                    Layout.fillWidth: true
                    placeholder: "例如 deepseek-flash"
                    onEdited: {
                        Settings.editingModel = text
                        Settings.resetTest()
                    }
                }
                ComboBox {
                    id: modelPickCombo
                    objectName: "modelPickCombo"
                    visible: Settings.testState === "ok" && Settings.testedModels.length > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: 32
                    model: Settings.testedModels
                    currentIndex: Settings.testedModels.indexOf(Settings.editingModel)
                    font.pixelSize: 12
                    displayText: currentIndex >= 0 ? currentText : "从可用模型里选一个（也可在上面手填）"
                    onActivated: function (index) {
                        const chosen = Settings.testedModels[index]
                        if (chosen !== undefined) {
                            modelInput.text = chosen
                            Settings.editingModel = chosen
                        }
                    }
                    background: Rectangle {
                        radius: 8
                        color: "#FFFFFF"
                        border.width: 1
                        border.color: modelPickCombo.activeFocus ? Theme.accent : "#DDD7CA"
                    }
                    contentItem: Text {
                        leftPadding: 9
                        rightPadding: 22
                        text: modelPickCombo.displayText
                        color: modelPickCombo.currentIndex >= 0 ? Theme.ink : Theme.inkSoft
                        font.pixelSize: 12
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }
                    indicator: Text {
                        x: modelPickCombo.width - width - 8
                        anchors.verticalCenter: parent.verticalCenter
                        text: "▾"
                        color: Theme.inkSoft
                        font.pixelSize: 11
                    }
                    delegate: ItemDelegate {
                        width: modelPickCombo.width
                        height: 28
                        contentItem: Text {
                            text: modelData
                            color: Theme.ink
                            font.pixelSize: 12
                            textFormat: Text.PlainText
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        background: Rectangle {
                            color: modelPickCombo.highlightedIndex === index ? Theme.accentTint : "#FFFFFF"
                        }
                    }
                    popup: Popup {
                        y: modelPickCombo.height + 3
                        width: modelPickCombo.width
                        padding: 3
                        topPadding: 3
                        bottomPadding: 3
                        leftPadding: 3
                        rightPadding: 3
                        implicitHeight: Math.min(280, contentItem.implicitHeight + topPadding + bottomPadding)
                        contentItem: ListView {
                            clip: true
                            implicitHeight: Math.min(280, contentHeight)
                            model: modelPickCombo.popup.visible ? modelPickCombo.delegateModel : null
                            currentIndex: modelPickCombo.highlightedIndex
                            ScrollIndicator.vertical: ScrollIndicator { }
                        }
                        background: Rectangle {
                            radius: 8
                            color: "#FFFFFF"
                            border.width: 1
                            border.color: Theme.line
                        }
                    }
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.preferredWidth: 420
                spacing: 5
                Text { text: "API Key"; color: Theme.inkSoft; font.pixelSize: 12 }
                SettingsInput {
                    id: keyInput
                    Layout.fillWidth: true
                    password: true
                    placeholder: Settings.editingHasKey ? "已保存，留空表示保持不变" : "粘贴 API Key"
                    onEdited: {
                        Settings.editingKey = text
                        Settings.resetTest()
                    }
                }
            }
        }

        Text {
            visible: Settings.testMessage.length > 0
            Layout.fillWidth: true
            text: Settings.testMessage
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Settings.testState === "ok" ? Theme.accent
                   : (Settings.testState === "fail" ? Theme.danger : Theme.inkSoft)
            font.pixelSize: 12
        }
        Text {
            visible: Settings.error.length > 0
            Layout.fillWidth: true
            text: Settings.error
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.danger
            font.pixelSize: 12
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Text {
                text: root.isNew ? "填好名称、API 地址和模型后才能保存"
                                 : "API Key 只存在本机，保存后不再显示"
                color: Theme.inkFaint
                font.pixelSize: 11
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                Layout.alignment: Qt.AlignVCenter
            }
            PoseButton {
                text: Settings.testState === "testing" ? "测试中…" : "测试连接"
                variant: "soft"
                enabled: Settings.testState !== "testing"
                Layout.alignment: Qt.AlignVCenter
                onClicked: Settings.testConnection()
            }
            PoseButton {
                text: "取消"
                variant: "soft"
                Layout.alignment: Qt.AlignVCenter
                onClicked: Settings.cancelEdit()
            }
            PoseButton {
                text: "保存"
                variant: "primary"
                Layout.alignment: Qt.AlignVCenter
                onClicked: Settings.saveEdit()
            }
        }
    }
}
