import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// v0.20：长期记忆库。
// 这里只留用户自己给过的信息（不再由 AI 编造）：
//   · 到期自动归档的阶段目标（目标 + 完成标准 + 你的回答 + 结果）
//   · 你标记「本阶段已完成」时的已完成记录
//   · 你对完成判定问题的回答 + 最终标准（决定）
//   · 你自己写下的决定 / 偏好 / 日期 / 记录 / 其他
// AI 过目目标、判定完成标准时会把这里（以及日历里未到的重要日期）一起带上作参考。
// 右侧「重要日期」来自日历，不重复存；改日期在「日历」里改。
Item {
    id: root
    objectName: "memoryModule"

    signal openGoalsRequested()
    signal openCalendarRequested()

    property string filterKind: "all"
    property bool formOpen: false
    property int editId: 0
    property string draftKind: "preference"
    property var expandedIds: ({})
    property int deleteArmedId: 0

    readonly property var allMemories: Memories.memories
    readonly property var filtered: {
        var rev = Memories.memoryCount
        var out = []
        var kind = root.filterKind
        var list = Memories.memories
        for (var i = 0; i < list.length; ++i) {
            if (kind === "all" || list[i].kind === kind)
                out.push(list[i])
        }
        return out
    }
    readonly property string errorText: Memories.error
    readonly property string noticeText: Memories.notice
    readonly property var upcomingDates: {
        var rev = ImportantDates.revision
        var out = []
        var evs = ImportantDates.events
        for (var i = 0; i < evs.length && out.length < 7; ++i) {
            if (evs[i].upcoming)
                out.push(evs[i])
        }
        return out
    }
    readonly property var filterDefs: [
        { key: "all", label: "全部" },
        { key: "goal", label: "目标" },
        { key: "decision", label: "决定" },
        { key: "preference", label: "偏好" },
        { key: "date", label: "日期" },
        { key: "record", label: "记录" },
        { key: "note", label: "其他" }
    ]
    readonly property var kindDefs: [
        { key: "decision", label: "决定" },
        { key: "preference", label: "偏好" },
        { key: "date", label: "日期" },
        { key: "record", label: "记录" },
        { key: "note", label: "其他" }
    ]

    function kindColor(kind) {
        if (kind === "decision")
            return "#8A6A1F"
        if (kind === "preference")
            return "#44657F"
        if (kind === "date")
            return "#8A4C62"
        if (kind === "goal" || kind === "record")
            return Theme.accent
        return Theme.inkSoft
    }
    function kindBg(kind) {
        if (kind === "decision")
            return "#FBF2DF"
        if (kind === "preference")
            return "#EDF3F8"
        if (kind === "date")
            return "#F8EEF2"
        if (kind === "goal" || kind === "record")
            return Theme.accentSoft
        return "#F3F0E9"
    }
    function countOf(kind) {
        var n = 0
        var list = Memories.memories
        for (var i = 0; i < list.length; ++i) {
            if (kind === "all" || list[i].kind === kind)
                ++n
        }
        return n
    }
    function isExpanded(id) {
        return root.expandedIds[id] === true
    }
    function toggleExpand(id) {
        var next = {}
        for (var k in root.expandedIds)
            next[k] = root.expandedIds[k]
        if (next[id])
            delete next[id]
        else
            next[id] = true
        root.expandedIds = next
    }
    function setFilter(key) {
        root.filterKind = key
        root.deleteArmedId = 0
        Memories.clearMessages()
    }
    function openAdd() {
        Memories.clearMessages()
        root.editId = 0
        root.draftKind = "preference"
        memTitleInput.text = ""
        memContentInput.text = ""
        root.formOpen = true
        root.deleteArmedId = 0
        Qt.callLater(function() { memTitleInput.forceActiveFocus() })
    }
    function openEdit(item) {
        Memories.clearMessages()
        root.editId = item.id
        root.draftKind = item.kind
        memTitleInput.text = item.title
        memContentInput.text = item.content
        root.formOpen = true
        root.deleteArmedId = 0
        Qt.callLater(function() {
            memTitleInput.forceActiveFocus()
            memTitleInput.selectAll()
        })
    }
    function cancelForm() {
        root.formOpen = false
        root.editId = 0
        memTitleInput.text = ""
        memContentInput.text = ""
        Memories.clearMessages()
    }
    function saveForm() {
        // 输入法可能还有未提交的组合段：先提交，再直接读输入框当前文字。
        Qt.inputMethod.commit()
        var ok = root.editId > 0
                ? Memories.updateMemory(root.editId, root.draftKind,
                                        memTitleInput.text, memContentInput.text)
                : Memories.addMemory(root.draftKind, memTitleInput.text, memContentInput.text)
        if (ok) {
            root.formOpen = false
            root.editId = 0
            memTitleInput.text = ""
            memContentInput.text = ""
        }
    }
    // 删除要点两次：先「删除」→ 变成「确认删除」→ 再点才真删（点别处/别的按钮自动取消）。
    function armDelete(id) {
        if (root.deleteArmedId === id) {
            if (Memories.removeMemory(id))
                root.deleteArmedId = 0
        } else {
            root.deleteArmedId = id
        }
    }
    function refreshPage() {
        root.deleteArmedId = 0
        Memories.clearMessages()
        Memories.refresh()
    }

    Component.onCompleted: {
        // 开发/截图用：--ui-memory-add 进入记忆页时直接打开「＋ 记一条」表单（普通启动该值为 false）。
        if (typeof uiMemoryAdd !== "undefined" && uiMemoryAdd === true)
            Qt.callLater(function() { root.openAdd() })
    }

    Rectangle {
        anchors.fill: card
        anchors.topMargin: 5
        radius: Theme.radiusCard
        color: "#13000000"
    }

    Rectangle {
        id: card
        anchors.fill: parent
        anchors.bottomMargin: 8
        radius: Theme.radiusCard
        color: Theme.surface
        border.width: 1
        border.color: "#EEE9DF"

        RowLayout {
            anchors.fill: parent
            anchors.margins: 22
            spacing: 22

            // ── 左：记忆列表 ─────────────────────────────────────────────
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Text {
                        text: "长期记忆"
                        color: Theme.ink
                        font.pixelSize: 20
                        font.weight: Font.DemiBold
                    }
                    Text {
                        text: Memories.memoryCount + " 条"
                        color: Theme.inkFaint
                        font.pixelSize: 12
                        Layout.alignment: Qt.AlignVCenter
                    }
                    Item { Layout.fillWidth: true }
                    PoseButton {
                        objectName: "memoryAddButton"
                        text: "＋ 记一条"
                        variant: "primary"
                        enabled: !root.formOpen
                        onClicked: root.openAdd()
                    }
                }

                Text {
                    Layout.fillWidth: true
                    Layout.topMargin: 5
                    text: "只放你自己给过的信息，AI 看目标时会参考这些"
                    color: Theme.inkSoft
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }

                Text {
                    Layout.fillWidth: true
                    Layout.topMargin: 6
                    visible: root.errorText.length > 0
                    text: root.errorText
                    color: Theme.danger
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }
                Text {
                    Layout.fillWidth: true
                    Layout.topMargin: 6
                    visible: root.noticeText.length > 0 && root.errorText.length === 0
                    text: root.noticeText
                    color: Theme.accent
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }

                Item { Layout.preferredHeight: 10 }

                // 类型筛选
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Repeater {
                        model: root.filterDefs

                        delegate: Rectangle {
                            id: filterChip
                            Layout.preferredHeight: 28
                            Layout.preferredWidth: filterLabel.implicitWidth + 22
                            radius: 14
                            color: root.filterKind === modelData.key
                                   ? Theme.accent
                                   : (filterMouse.containsMouse ? "#F4F1EA" : "#00F4F1EA")
                            border.width: 1
                            border.color: root.filterKind === modelData.key ? Theme.accent : Theme.line
                            Behavior on color { ColorAnimation { duration: 90 } }

                            Text {
                                id: filterLabel
                                anchors.centerIn: parent
                                text: modelData.label + " " + root.countOf(modelData.key)
                                color: root.filterKind === modelData.key ? "#FFFFFF" : Theme.inkSoft
                                font.pixelSize: 12
                                font.weight: root.filterKind === modelData.key ? Font.DemiBold : Font.Normal
                            }
                            MouseArea {
                                id: filterMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.setFilter(modelData.key)
                            }
                        }
                    }
                    Item { Layout.fillWidth: true }
                }

                // 记一条 / 修改记忆（表单）
                Rectangle {
                    Layout.fillWidth: true
                    Layout.topMargin: 10
                    visible: root.formOpen
                    implicitHeight: memForm.implicitHeight + 24
                    radius: 12
                    color: "#F7FAF8"
                    border.width: 1
                    border.color: "#D7E6DF"

                    ColumnLayout {
                        id: memForm
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        anchors.topMargin: 12
                        spacing: 8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                text: root.editId > 0 ? "修改记忆" : "记一条"
                                color: Theme.ink
                                font.pixelSize: 14
                                font.weight: Font.DemiBold
                            }
                            Item { Layout.fillWidth: true }
                            Text {
                                text: "只记你写过的信息，自动生成的要去原处改"
                                color: Theme.inkFaint
                                font.pixelSize: 11
                                visible: root.editId === 0
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Repeater {
                                model: root.kindDefs

                                delegate: Rectangle {
                                    id: kindChip
                                    Layout.preferredHeight: 28
                                    Layout.preferredWidth: kindLabel.implicitWidth + 22
                                    radius: 14
                                    color: root.draftKind === modelData.key
                                           ? root.kindColor(modelData.key)
                                           : (kindMouse.containsMouse ? root.kindBg(modelData.key) : "#00FFFFFF")
                                    border.width: 1
                                    border.color: root.draftKind === modelData.key
                                                  ? root.kindColor(modelData.key) : Theme.line
                                    Behavior on color { ColorAnimation { duration: 90 } }

                                    Text {
                                        id: kindLabel
                                        anchors.centerIn: parent
                                        text: modelData.label
                                        color: root.draftKind === modelData.key ? "#FFFFFF" : Theme.inkSoft
                                        font.pixelSize: 12
                                        font.weight: root.draftKind === modelData.key ? Font.DemiBold : Font.Normal
                                    }
                                    MouseArea {
                                        id: kindMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            root.draftKind = modelData.key
                                            Memories.clearMessages()
                                        }
                                    }
                                }
                            }
                            Item { Layout.fillWidth: true }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 36
                            radius: 9
                            color: "#FFFFFF"
                            border.width: 1
                            border.color: memTitleInput.activeFocus ? Theme.accent : "#DDD7CA"
                            Behavior on border.color { ColorAnimation { duration: 100 } }

                            TextInput {
                                id: memTitleInput
                                objectName: "memoryTitleInput"
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                verticalAlignment: TextInput.AlignVCenter
                                font.pixelSize: 14
                                color: Theme.ink
                                selectionColor: Theme.accentSoft
                                selectedTextColor: Theme.ink
                                selectByMouse: true
                                clip: true
                                maximumLength: 60
                                onTextEdited: Memories.clearMessages()
                                onAccepted: root.saveForm()
                            }
                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: 11
                                anchors.verticalCenter: parent.verticalCenter
                                visible: memTitleInput.text.length === 0
                                         && memTitleInput.preeditText.length === 0
                                         && !memTitleInput.inputMethodComposing
                                text: "要记住什么？一句话写清楚（最多 60 字）"
                                color: Theme.inkFaint
                                font.pixelSize: 13
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 74
                            radius: 9
                            color: "#FFFFFF"
                            border.width: 1
                            border.color: memContentInput.activeFocus ? Theme.accent : "#DDD7CA"
                            Behavior on border.color { ColorAnimation { duration: 100 } }

                            TextArea {
                                id: memContentInput
                                objectName: "memoryContentInput"
                                anchors.fill: parent
                                anchors.margins: 2
                                padding: 9
                                font.pixelSize: 13
                                color: Theme.ink
                                selectionColor: Theme.accentSoft
                                selectedTextColor: Theme.ink
                                selectByMouse: true
                                wrapMode: TextEdit.Wrap
                                background: null
                                clip: true
                                onTextChanged: Memories.clearMessages()
                            }
                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: 11
                                anchors.top: parent.top
                                anchors.topMargin: 10
                                visible: memContentInput.text.length === 0
                                         && memContentInput.preeditText.length === 0
                                         && !memContentInput.inputMethodComposing
                                text: "补充细节（可选）"
                                color: Theme.inkFaint
                                font.pixelSize: 13
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                Layout.fillWidth: true
                                text: "记下后一直留着，AI 会参考，不会瞎编"
                                color: Theme.inkFaint
                                font.pixelSize: 11
                                wrapMode: Text.Wrap
                            }
                            PoseButton {
                                objectName: "memoryCancelButton"
                                text: "取消"
                                variant: "text"
                                Layout.alignment: Qt.AlignVCenter
                                onClicked: root.cancelForm()
                            }
                            PoseButton {
                                objectName: "memorySaveButton"
                                text: root.editId > 0 ? "保存修改" : "记下"
                                variant: "primary"
                                Layout.alignment: Qt.AlignVCenter
                                onClicked: root.saveForm()
                            }
                        }
                    }
                }

                Item { Layout.preferredHeight: 10 }

                // 记忆列表
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    ColumnLayout {
                        visible: root.filtered.length === 0
                        anchors.centerIn: parent
                        width: Math.min(500, parent.width - 30)
                        spacing: 8

                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: root.allMemories.length === 0 ? "还没有长期记忆" : "这一类还没有记忆"
                            color: Theme.ink
                            font.pixelSize: 18
                            font.weight: Font.DemiBold
                        }
                        Text {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            text: root.allMemories.length === 0
                                  ? "到期的目标会自动收进来，完成记录也会记在这里\n也可以点「＋ 记一条」，写点想长期记住的事"
                                  : "换个分类看看，或者点「＋ 记一条」"
                            color: Theme.inkSoft
                            font.pixelSize: 13
                            lineHeight: 1.4
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }
                    }

                    ListView {
                        id: memoriesList
                        anchors.fill: parent
                        visible: root.filtered.length > 0
                        clip: true
                        spacing: 8
                        model: root.filtered
                        boundsBehavior: Flickable.StopAtBounds
                        flickableDirection: Flickable.VerticalFlick

                        ScrollBar.vertical: ScrollBar {
                            policy: memoriesList.contentHeight > memoriesList.height
                                    ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                            width: 8
                        }

                        delegate: Rectangle {
                            id: memCard
                            width: memoriesList.width - 16
                            height: memCol.implicitHeight + 24
                            radius: 12
                            color: "#FFFFFF"
                            border.width: 1
                            border.color: "#ECEAE2"

                            ColumnLayout {
                                id: memCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 11
                                spacing: 5

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    Rectangle {
                                        Layout.preferredHeight: 20
                                        Layout.preferredWidth: memKindLabel.implicitWidth + 16
                                        radius: 10
                                        color: root.kindBg(modelData.kind)
                                        Text {
                                            id: memKindLabel
                                            anchors.centerIn: parent
                                            text: modelData.kindLabel
                                            color: root.kindColor(modelData.kind)
                                            font.pixelSize: 11
                                            font.weight: Font.DemiBold
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.title
                                        textFormat: Text.PlainText
                                        color: Theme.ink
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                        wrapMode: Text.Wrap
                                        maximumLineCount: 2
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        text: modelData.dateLabel
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                        Layout.alignment: Qt.AlignTop
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    visible: modelData.content.length > 0
                                    text: modelData.content
                                    textFormat: Text.PlainText
                                    color: Theme.inkSoft
                                    font.pixelSize: 13
                                    lineHeight: 1.4
                                    wrapMode: Text.Wrap
                                    maximumLineCount: root.isExpanded(modelData.id) ? 500 : 4
                                    elide: root.isExpanded(modelData.id) ? Text.ElideNone : Text.ElideRight
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 1
                                    spacing: 6

                                    Text {
                                        text: modelData.sourceLabel
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                        textFormat: Text.PlainText
                                    }
                                    PoseButton {
                                        visible: modelData.content.length > 90
                                        text: root.isExpanded(modelData.id) ? "收起" : "展开全文"
                                        variant: "text"
                                        onClicked: root.toggleExpand(modelData.id)
                                    }
                                    Item { Layout.fillWidth: true }
                                    PoseButton {
                                        visible: modelData.canEdit === true && !root.formOpen
                                        objectName: "memoryEditButton"
                                        text: "修改"
                                        variant: "text"
                                        onClicked: root.openEdit(modelData)
                                    }
                                    PoseButton {
                                        visible: !root.formOpen
                                        objectName: "memoryDeleteButton"
                                        text: root.deleteArmedId === modelData.id ? "确认删除" : "删除"
                                        variant: "text"
                                        foreground: Theme.danger
                                        onClicked: root.armDelete(modelData.id)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ── 右：重要日期 + 说明 ───────────────────────────────────────
            Rectangle {
                Layout.preferredWidth: 268
                Layout.fillHeight: true
                radius: 14
                color: "#FBF9F4"
                border.width: 1
                border.color: "#F0ECE3"

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 16
                    spacing: 0

                    Text {
                        text: "重要日期"
                        color: Theme.ink
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                    }
                    Text {
                        Layout.topMargin: 2
                        text: "来自日历 · AI 也会参考"
                        color: Theme.inkFaint
                        font.pixelSize: 11
                    }

                    Item { Layout.preferredHeight: 10 }

                    Repeater {
                        model: root.upcomingDates

                        delegate: Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 46
                            radius: 9
                            color: "#FFFFFF"
                            border.width: 1
                            border.color: "#EEEAE0"
                            Layout.bottomMargin: 6

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                spacing: 8

                                Text {
                                    Layout.preferredWidth: 78
                                    text: modelData.dateText
                                    color: modelData.isNext ? Theme.accent : Theme.inkSoft
                                    font.pixelSize: 11
                                    font.weight: modelData.isNext ? Font.DemiBold : Font.Normal
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.title
                                    textFormat: Text.PlainText
                                    color: Theme.ink
                                    font.pixelSize: 13
                                    font.weight: Font.Medium
                                    elide: Text.ElideRight
                                }
                                Text {
                                    text: modelData.countdownText
                                    color: modelData.isNext ? Theme.accent : Theme.inkFaint
                                    font.pixelSize: 11
                                    font.weight: modelData.isNext ? Font.DemiBold : Font.Normal
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: root.upcomingDates.length === 0
                        text: "日历里还没有未来的重要日子，去「日历」加一个吧"
                        color: Theme.inkFaint
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.35
                    }

                    PoseButton {
                        Layout.topMargin: 2
                        text: "去「日历」"
                        variant: "text"
                        onClicked: root.openCalendarRequested()
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.topMargin: 10
                        Layout.bottomMargin: 10
                        Layout.preferredHeight: 1
                        color: Theme.line
                    }

                    Text {
                        text: "这里放什么"
                        color: Theme.ink
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.topMargin: 5
                        text: "· 到期归档的目标\n· 你标记完成时的记录\n· 你对完成判定问题的回答\n· 你自己记下的决定 / 偏好 / 日期\n\n这些只给 AI 当参考，不会替你瞎编"
                        color: Theme.inkSoft
                        font.pixelSize: 12
                        lineHeight: 1.45
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                    }

                    Item { Layout.fillHeight: true }

                    PoseButton {
                        text: "去「目标」看看 →"
                        variant: "text"
                        onClicked: root.openGoalsRequested()
                    }
                }
            }
        }
    }
}
