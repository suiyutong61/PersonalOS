import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// v0.22（M2）「设置 → 记忆管理」：方案 A。
//  ① AI 现在能看到什么：摘要预览（与 GoalViewModel::buildMemoryDigest 同源）+ 统计 + 上限说明
//  ② 全部记忆：搜索 / 来源·类型筛选 / 展开全文 / 在摘要 ✓·未进摘要 / 手写可改可删、自动只读可删
//  ③ 手写记忆：＋记一条 / 修改（同一张表单；校验沿用 Memories.addMemory / updateMemory）
//  ④ 删除：两步确认；自动条目删除由 Memories.removeMemory 记「已删除指纹」（同内容不补回）
// 说明：记忆平时不在主界面显示；这个管理页只出现在设置里。QML 回归入口见 第二轮工程网 §4.1。
Item {
    id: root
    objectName: "memoryAdminPage"

    // ── 供 offscreen UI flow-check 调用的状态（名字按 第二轮工程网 §4.1 固定）──
    property bool formOpen: false
    property string formMode: "add"       // add | edit
    property int editingId: 0
    property string formKind: "decision"
    property int deleteArmedId: 0
    property int expandedId: 0
    property string searchQuery: ""
    property string sourceFilter: "all"   // all | auto | manual
    property string kindFilter: "all"
    readonly property int filteredCount: filteredMemories.length

    // 摘要预览（显式刷新：Memories/Goals 变化或本地动作后）
    property string previewText: ""
    property var digestIds: []
    property int previewNonDate: 0
    property int previewDate: 0
    property int previewChars: 0
    property string pageError: ""

    readonly property var manualKinds: [
        { key: "decision", label: "决定" },
        { key: "preference", label: "偏好" },
        { key: "date", label: "日期" },
        { key: "record", label: "记录" },
        { key: "note", label: "其他" }
    ]
    readonly property var kindOptions: [
        { key: "all", label: "全部类型" },
        { key: "goal", label: "目标" },
        { key: "decision", label: "决定" },
        { key: "preference", label: "偏好" },
        { key: "date", label: "日期" },
        { key: "record", label: "记录" },
        { key: "note", label: "其他" }
    ]

    function kindLabel(kind) {
        for (var i = 0; i < root.kindOptions.length; ++i) {
            if (root.kindOptions[i].key === kind)
                return root.kindOptions[i].label
        }
        return kind
    }
    function kindPalette(kind) {
        if (kind === "goal") return { bg: "#EEF3F8", fg: "#2B4659" }
        if (kind === "decision") return { bg: "#E9F2EE", fg: "#174A3B" }
        if (kind === "preference") return { bg: "#F5EAD6", fg: "#7A5A16" }
        if (kind === "date") return { bg: "#FBF2DF", fg: "#5E4710" }
        if (kind === "record") return { bg: "#F0EDF7", fg: "#4B3F70" }
        return { bg: "#F1EFE9", fg: "#5A5C54" }
    }
    function kindLabelOf(k) { return kindLabel(k) }

    function refreshPreview() {
        const p = Goals.memoryDigestPreview() || {}
        root.previewText = p.text || ""
        root.digestIds = p.includedIds || []
        root.previewNonDate = p.nonDateCount || 0
        root.previewDate = p.dateCount || 0
        root.previewChars = p.chars || 0
    }

    // 过滤后的列表（绑定：Memories.memories / 搜索 / 筛选变了就重算）
    readonly property var filteredMemories: {
        const all = Memories.memories || []
        const q = root.searchQuery.trim().toLowerCase()
        const out = []
        for (var i = 0; i < all.length; ++i) {
            const m = all[i]
            if (root.sourceFilter === "auto" && m.isAuto !== true) continue
            if (root.sourceFilter === "manual" && m.isAuto === true) continue
            if (root.kindFilter !== "all" && m.kind !== root.kindFilter) continue
            if (q.length > 0) {
                const t = (m.title || "").toLowerCase()
                const c = (m.content || "").toLowerCase()
                if (t.indexOf(q) < 0 && c.indexOf(q) < 0) continue
            }
            out.push(m)
        }
        return out
    }

    function inDigest(id) {
        return root.digestIds.indexOf(id) >= 0
    }
    // 复核 P2-5：来源说明用人话 + 映射到目标标题，不把内部字段名丢给用户。
    function goalTitleById(gid) {
        if (!(gid > 0))
            return ""
        const active = Goals.documents || []
        for (var i = 0; i < active.length; ++i) {
            if (active[i].id === gid)
                return active[i].title || ""
        }
        const arch = Goals.archivedGoals || []
        for (var j = 0; j < arch.length; ++j) {
            if (arch[j].id === gid)
                return arch[j].title || ""
        }
        return ""
    }
    function sourceDetail(m) {
        if (m.isAuto !== true)
            return "你自己写的（可以修改 / 删除）"
        if (m.kind === "date")
            return "来自日历里的重要日期（自动同步）"
        const t = root.goalTitleById(m.sourceGoalId)
        const where = t.length > 0 ? "：《" + t + "》" : "（原目标已删除）"
        if (m.source === "goal_archive")
            return "来自目标归档" + where
        if (m.source === "goal_complete")
            return "来自目标完成记录" + where
        if (m.source === "goal_answers")
            return "来自完成判定问答" + where
        return "自动生成"
    }

    // ── QML 回归入口（名字固定，见 第二轮工程网 §4.1）──
    function openAdd() {
        root.formOpen = true
        root.formMode = "add"
        root.editingId = 0
        root.formKind = "decision"
        root.deleteArmedId = 0
        Memories.clearMessages()
        titleInput.text = ""
        contentInput.text = ""
        Qt.callLater(function () { titleInput.forceActiveFocus() })
    }
    function openEdit(id) {
        const all = Memories.memories || []
        for (var i = 0; i < all.length; ++i) {
            const m = all[i]
            if (m.id === id) {
                if (m.canEdit !== true)
                    return
                root.formOpen = true
                root.formMode = "edit"
                root.editingId = id
                root.formKind = m.kind || "decision"
                root.deleteArmedId = 0
                Memories.clearMessages()
                titleInput.text = m.title || ""
                contentInput.text = m.content || ""
                Qt.callLater(function () { titleInput.forceActiveFocus() })
                return
            }
        }
    }
    function saveForm() {
        const title = (titleInput.text || "").trim()
        const content = contentInput.text || ""
        let ok = false
        if (root.formMode === "edit" && root.editingId > 0)
            ok = Memories.updateMemory(root.editingId, root.formKind, title, content)
        else
            ok = Memories.addMemory(root.formKind, title, content)
        if (ok) {
            root.formOpen = false
            root.editingId = 0
            titleInput.text = ""
            contentInput.text = ""
            root.refreshPreview()
        }
    }
    function cancelForm() {
        root.formOpen = false
        root.editingId = 0
        Memories.clearMessages()
    }
    function setFormKind(kind) {
        root.formKind = kind
    }
    function armDelete(id) {
        root.deleteArmedId = (root.deleteArmedId === id) ? 0 : id
    }
    function confirmDelete(id) {
        if (root.deleteArmedId !== id)
            return
        if (Memories.removeMemory(id)) {
            root.deleteArmedId = 0
            if (root.expandedId === id)
                root.expandedId = 0
            root.refreshPreview()
        }
    }
    function cancelDelete() { root.deleteArmedId = 0 }
    function setSearch(text) {
        root.deleteArmedId = 0
        searchInput.text = text || ""
        root.searchQuery = text || ""
    }
    function setSourceFilter(s) { root.deleteArmedId = 0; root.sourceFilter = s }
    function setKindFilter(k) { root.deleteArmedId = 0; root.kindFilter = k }
    // 复核 P2-4：点其他行 / 折叠任一行 → 撤销「确认删除」待确认态。
    function toggleExpand(id) {
        root.deleteArmedId = 0
        root.expandedId = (root.expandedId === id) ? 0 : id
    }
    function clearFilters() {
        root.setSearch("")
        root.sourceFilter = "all"
        root.kindFilter = "all"
    }

    Connections {
        target: Memories
        function onChanged() { root.refreshPreview() }
    }
    Connections {
        target: Goals
        function onChanged() { root.refreshPreview() }
    }
    Component.onCompleted: {
        Memories.refresh()
        root.refreshPreview()
        if (typeof uiMemoryExpand !== "undefined" && uiMemoryExpand > 0)
            root.expandedId = uiMemoryExpand
        if (typeof uiMemoryArmDelete !== "undefined" && uiMemoryArmDelete > 0) {
            root.expandedId = uiMemoryArmDelete
            root.deleteArmedId = uiMemoryArmDelete
        }
        if (typeof uiMemoryScroll !== "undefined" && uiMemoryScroll > 0)
            scrollTimer.start()
    }

    // 复核 P2-7：等布局 / contentHeight 稳定后再滚（原先 callLater 时 contentHeight 还没算好，会被 clamp）。
    Timer {
        id: scrollTimer
        interval: 120
        repeat: false
        onTriggered: {
            const maxY = Math.max(0, flick.contentHeight - flick.height)
            flick.contentY = Math.min(Math.max(0, uiMemoryScroll), maxY)
        }
    }

    // ── 外层：标题 + 可滚动内容 ───────────────────────────────────────
    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Text {
            text: "记忆管理"
            color: Theme.ink
            font.pixelSize: 22
            font.weight: Font.DemiBold
        }
        Item { Layout.preferredHeight: 6 }
        Text {
            Layout.fillWidth: true
            text: "在这里看 AI 参考了哪几条记忆，也能删掉记错的\nAI 只看下面这段摘要，不会自己多编"
            color: Theme.inkSoft
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
        Item { Layout.preferredHeight: 14 }

        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: contentCol.implicitHeight + 12
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            ColumnLayout {
                id: contentCol
                width: flick.width - 12
                spacing: 14

                // ───────────────────────── ① AI 摘要预览 ─────────────────────────
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: previewCol.implicitHeight + 32
                    radius: 14
                    color: "#FBF9F4"
                    border.width: 1
                    border.color: "#E7E1D5"

                    ColumnLayout {
                        id: previewCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        anchors.topMargin: 16
                        spacing: 8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                text: "① AI 现在能看到什么"
                                color: Theme.ink
                                font.pixelSize: 16
                                font.weight: Font.DemiBold
                            }
                            Item { Layout.fillWidth: true }
                            Text {
                                text: "摘要预览"
                                color: Theme.inkFaint
                                font.pixelSize: 11
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: "AI 只看上面这一段，标了「在摘要 ✓」的才会给 AI 看"
                            color: Theme.inkSoft
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: previewText.implicitHeight + 24
                            radius: 10
                            color: Theme.surface
                            border.width: 1
                            border.color: Theme.line

                            Text {
                                id: previewText
                                objectName: "memoryDigestPreviewText"
                                x: 12
                                y: 12
                                width: parent.width - 24
                                text: root.previewText.length > 0
                                      ? root.previewText
                                      : "还没有记忆，归档目标或加个日历标记后会自动记下来"
                                color: root.previewText.length > 0 ? Theme.ink : Theme.inkFaint
                                font.pixelSize: 13
                                lineHeight: 1.45
                                wrapMode: Text.Wrap
                                textFormat: Text.PlainText
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: "本次：非日期 " + root.previewNonDate + " 条 + 日期 " + root.previewDate + " 条 · 约 "
                                  + root.previewChars + " 字　（上限：非日期 10 条 / 每条前 100 字 / 摘要 ≤1400 字；日期：未来 ≤6 条 + 近 30 天已过 ≤3 条）"
                            color: Theme.inkSoft
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                        Text {
                            Layout.fillWidth: true
                            text: "会带记忆的 AI：目标过目 · 改目标差分 · 完成判定（提问＋最终）　｜　不带：复盘日报、任务总结"
                            color: Theme.inkFaint
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }
                }

                // ───────────────────────── ② 全部记忆 ─────────────────────────
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: listCol.implicitHeight + 32
                    radius: 14
                    color: Theme.surface
                    border.width: 1
                    border.color: "#E7E1D5"

                    ColumnLayout {
                        id: listCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        anchors.topMargin: 16
                        spacing: 10

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            Text {
                                text: "② 全部记忆"
                                color: Theme.ink
                                font.pixelSize: 16
                                font.weight: Font.DemiBold
                            }
                            Text {
                                objectName: "memoryCountLabel"
                                text: "共 " + Memories.memoryCount + " 条"
                                color: Theme.accent
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                Layout.alignment: Qt.AlignVCenter
                            }
                            Item { Layout.fillWidth: true }
                            PoseButton {
                                objectName: "memoryAddButton"
                                visible: !root.formOpen
                                text: "＋ 记一条"
                                variant: "soft"
                                onClicked: root.openAdd()
                            }
                        }

                        // 搜索框
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 36
                            radius: 9
                            color: "#FBF9F4"
                            border.width: 1
                            border.color: Theme.line

                            TextInput {
                                id: searchInput
                                objectName: "memorySearchInput"
                                anchors.left: parent.left
                                anchors.leftMargin: 10
                                anchors.right: clearSearch.left
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                verticalAlignment: TextInput.AlignVCenter
                                clip: true
                                color: Theme.ink
                                font.pixelSize: 13
                                selectByMouse: true
                                maximumLength: 80
                                onTextEdited: root.searchQuery = text
                            }
                            Text {
                                anchors.left: searchInput.left
                                anchors.verticalCenter: parent.verticalCenter
                                visible: searchInput.text.length === 0
                                text: "搜索标题或内容…"
                                color: Theme.inkFaint
                                font.pixelSize: 13
                            }
                            Text {
                                id: clearSearch
                                anchors.right: parent.right
                                anchors.rightMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                visible: searchInput.text.length > 0
                                text: "×"
                                color: Theme.inkFaint
                                font.pixelSize: 16
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.setSearch("")
                                }
                            }
                        }

                        // 来源筛选
                        Flow {
                            Layout.fillWidth: true
                            spacing: 6
                            Repeater {
                                model: [
                                    { key: "all", label: "全部" },
                                    { key: "auto", label: "自动" },
                                    { key: "manual", label: "手写" }
                                ]
                                delegate: Rectangle {
                                    height: 26
                                    width: sfLabel.implicitWidth + 20
                                    radius: 13
                                    color: root.sourceFilter === modelData.key ? Theme.accentSoft : "#F6F4EF"
                                    border.width: root.sourceFilter === modelData.key ? 1 : 0
                                    border.color: Theme.accent
                                    Text {
                                        id: sfLabel
                                        anchors.centerIn: parent
                                        text: modelData.label
                                        color: root.sourceFilter === modelData.key ? Theme.accent : Theme.inkSoft
                                        font.pixelSize: 12
                                        font.weight: root.sourceFilter === modelData.key ? Font.DemiBold : Font.Normal
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.setSourceFilter(modelData.key)
                                    }
                                }
                            }
                        }
                        // 类型筛选
                        Flow {
                            Layout.fillWidth: true
                            spacing: 6
                            Repeater {
                                model: root.kindOptions
                                delegate: Rectangle {
                                    height: 26
                                    width: kfLabel.implicitWidth + 18
                                    radius: 13
                                    color: root.kindFilter === modelData.key ? "#FBF2DF" : "#F6F4EF"
                                    border.width: root.kindFilter === modelData.key ? 1 : 0
                                    border.color: "#C99A2E"
                                    Text {
                                        id: kfLabel
                                        anchors.centerIn: parent
                                        text: modelData.label
                                        color: root.kindFilter === modelData.key ? "#5E4710" : Theme.inkSoft
                                        font.pixelSize: 12
                                        font.weight: root.kindFilter === modelData.key ? Font.DemiBold : Font.Normal
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.setKindFilter(modelData.key)
                                    }
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                objectName: "memoryFilteredCount"
                                text: "显示 " + root.filteredCount + " / 共 " + Memories.memoryCount + " 条"
                                color: Theme.inkFaint
                                font.pixelSize: 12
                            }
                            Item { Layout.fillWidth: true }
                            Text {
                                visible: root.searchQuery.length > 0 || root.sourceFilter !== "all" || root.kindFilter !== "all"
                                text: "清空筛选"
                                color: Theme.accent
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.clearFilters()
                                }
                            }
                        }

                        // 提示 / 错误（非表单）
                        Text {
                            Layout.fillWidth: true
                            visible: !root.formOpen && Memories.error.length > 0
                            text: Memories.error
                            color: Theme.danger
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: !root.formOpen && Memories.error.length === 0 && Memories.notice.length > 0
                            text: Memories.notice
                            color: Theme.accent
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }

                        // 手写表单（新增 / 修改）
                        Rectangle {
                            Layout.fillWidth: true
                            visible: root.formOpen
                            implicitHeight: formCol.implicitHeight + 26
                            radius: 12
                            color: "#FBF9F4"
                            border.width: 1
                            border.color: "#CFE0D8"

                            ColumnLayout {
                                id: formCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 12
                                spacing: 8

                                Text {
                                    text: root.formMode === "edit" ? "修改这条手写记忆" : "记一条（手写记忆）"
                                    color: Theme.ink
                                    font.pixelSize: 15
                                    font.weight: Font.DemiBold
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Text { text: "类型"; color: Theme.inkSoft; font.pixelSize: 12; Layout.preferredWidth: 30 }
                                    Repeater {
                                        model: root.manualKinds
                                        delegate: Rectangle {
                                            height: 28
                                            width: mkLabel.implicitWidth + 20
                                            radius: 14
                                            color: root.formKind === modelData.key ? Theme.accentSoft : Theme.surface
                                            border.width: 1
                                            border.color: root.formKind === modelData.key ? Theme.accent : Theme.line
                                            Text {
                                                id: mkLabel
                                                anchors.centerIn: parent
                                                text: modelData.label
                                                color: root.formKind === modelData.key ? Theme.accent : Theme.inkSoft
                                                font.pixelSize: 12
                                                font.weight: root.formKind === modelData.key ? Font.DemiBold : Font.Normal
                                            }
                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: root.setFormKind(modelData.key)
                                            }
                                        }
                                    }
                                }
                                Text { text: "标题（必填，最多 60 字）"; color: Theme.inkSoft; font.pixelSize: 12 }
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 34
                                    radius: 8
                                    color: Theme.surface
                                    border.width: 1
                                    border.color: Theme.line
                                    TextInput {
                                        id: titleInput
                                        objectName: "memoryTitleInput"
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        verticalAlignment: TextInput.AlignVCenter
                                        clip: true
                                        color: Theme.ink
                                        font.pixelSize: 13
                                        selectByMouse: true
                                        maximumLength: 60
                                    }
                                }
                                Text { text: "内容（可选，最多 2000 字）"; color: Theme.inkSoft; font.pixelSize: 12 }
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 84
                                    radius: 8
                                    color: Theme.surface
                                    border.width: 1
                                    border.color: Theme.line
                                    TextEdit {
                                        id: contentInput
                                        objectName: "memoryContentInput"
                                        anchors.fill: parent
                                        anchors.margins: 8
                                        color: Theme.ink
                                        font.pixelSize: 13
                                        selectByMouse: true
                                        wrapMode: TextEdit.Wrap
                                        clip: true
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: Memories.error.length > 0
                                    text: Memories.error
                                    color: Theme.danger
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Item { Layout.fillWidth: true }
                                    PoseButton {
                                        objectName: "memoryCancelButton"
                                        text: "取消"
                                        variant: "text"
                                        onClicked: root.cancelForm()
                                    }
                                    PoseButton {
                                        objectName: "memorySaveButton"
                                        text: root.formMode === "edit" ? "保存修改" : "保存"
                                        variant: "primary"
                                        onClicked: root.saveForm()
                                    }
                                }
                            }
                        }

                        // 列表 / 空态
                        Text {
                            Layout.fillWidth: true
                            visible: root.filteredCount === 0
                            text: Memories.memoryCount === 0
                                  ? "还没有记忆，可以点右上「＋ 记一条」写一条"
                                  : "没有符合条件的记忆"
                            color: Theme.inkFaint
                            font.pixelSize: 13
                            wrapMode: Text.Wrap
                            topPadding: 10
                            bottomPadding: 10
                        }

                        Repeater {
                            model: root.filteredMemories
                            delegate: Rectangle {
                                id: memCard
                                property var m: modelData
                                property bool expanded: root.expandedId === m.id
                                property bool armed: root.deleteArmedId === m.id
                                property bool mine: m.canEdit === true
                                Layout.fillWidth: true
                                implicitHeight: memBody.implicitHeight + 20
                                radius: 11
                                color: expanded ? "#FBF9F4" : "#FDFCF8"
                                border.width: 1
                                border.color: expanded ? "#CFE0D8" : Theme.lineSoft

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: root.toggleExpand(memCard.m.id)
                                }

                                ColumnLayout {
                                    id: memBody
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    anchors.topMargin: 10
                                    spacing: 4

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        Rectangle {
                                            Layout.preferredWidth: 42
                                            Layout.preferredHeight: 22
                                            radius: 11
                                            color: root.kindPalette(memCard.m.kind).bg
                                            Text {
                                                anchors.centerIn: parent
                                                text: memCard.m.kindLabel || root.kindLabel(memCard.m.kind)
                                                color: root.kindPalette(memCard.m.kind).fg
                                                font.pixelSize: 11
                                                font.weight: Font.DemiBold
                                            }
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: memCard.m.title
                                            color: Theme.ink
                                            font.pixelSize: 14
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                            textFormat: Text.PlainText
                                        }
                                        Rectangle {
                                            Layout.preferredWidth: digLabel.implicitWidth + 16
                                            Layout.preferredHeight: 22
                                            radius: 11
                                            color: root.inDigest(memCard.m.id) ? Theme.accentSoft : "#F1EFE9"
                                            Text {
                                                id: digLabel
                                                anchors.centerIn: parent
                                                text: root.inDigest(memCard.m.id) ? "在摘要 ✓" : "未进摘要"
                                                color: root.inDigest(memCard.m.id) ? Theme.accent : Theme.inkFaint
                                                font.pixelSize: 11
                                                font.weight: Font.DemiBold
                                            }
                                        }
                                        Text {
                                            text: memCard.expanded ? "▾" : "▸"
                                            color: Theme.inkFaint
                                            font.pixelSize: 13
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        visible: !memCard.expanded
                                        text: memCard.m.content || "（没有补充内容）"
                                        color: Theme.inkSoft
                                        font.pixelSize: 13
                                        elide: Text.ElideRight
                                        maximumLineCount: 1
                                        textFormat: Text.PlainText
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: (memCard.m.sourceLabel || "") + " · " + (memCard.m.dateLabel || "")
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                    }

                                    // 展开：全文 + 来源说明 + 操作
                                    Text {
                                        Layout.fillWidth: true
                                        visible: memCard.expanded
                                        text: memCard.m.content || "（没有补充内容）"
                                        color: Theme.ink
                                        font.pixelSize: 13
                                        lineHeight: 1.45
                                        wrapMode: Text.Wrap
                                        textFormat: Text.PlainText
                                        topPadding: 4
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: memCard.expanded
                                        text: "来源：" + root.sourceDetail(memCard.m)
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                        wrapMode: Text.Wrap
                                        textFormat: Text.PlainText
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        visible: memCard.expanded
                                        spacing: 8
                                        Text {
                                            text: memCard.mine ? "手写条目：可改可删" : "自动条目：只读，只能删（要改去原目标 / 日历）"
                                            color: Theme.inkFaint
                                            font.pixelSize: 11
                                            Layout.fillWidth: true
                                            wrapMode: Text.Wrap
                                        }
                                        PoseButton {
                                            visible: memCard.armed
                                            text: "取消"
                                            variant: "text"
                                            onClicked: root.cancelDelete()
                                        }
                                        PoseButton {
                                            objectName: "memoryDeleteButton"
                                            visible: !memCard.armed
                                            text: "删除"
                                            variant: "text"
                                            foreground: Theme.danger
                                            onClicked: root.armDelete(memCard.m.id)
                                        }
                                        PoseButton {
                                            objectName: "memoryConfirmDeleteButton"
                                            visible: memCard.armed
                                            text: "确认删除"
                                            variant: "soft"
                                            foreground: Theme.danger
                                            onClicked: root.confirmDelete(memCard.m.id)
                                        }
                                        PoseButton {
                                            objectName: "memoryEditButton"
                                            visible: memCard.mine && !memCard.armed
                                            text: "修改"
                                            variant: "soft"
                                            onClicked: root.openEdit(memCard.m.id)
                                        }
                                    }
                                }
                            }
                        }

                        Item { Layout.preferredHeight: 4 }
                    }
                }
            }
        }
    }
}
