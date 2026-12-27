import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Dialogs
import POSE
import POSE.App 1.0

// 「目标」模块（v0.13）：长期保存的目标文档（阶段目标 / 展望目标）。
//  - 列表 → 详情 → 新建/编辑；编辑页 = 标题输入框 + 选择框（阶段目标 / 展望目标）+ 正文 + 导入/保存；
//  - 标题可留空（自动取正文第一行）；
//  - 正文限制 20000 字；.txt / .md / .markdown / .docx 可直接导入（只取文字）再保存；
//  - 保存后可以点「让 AI 过目」：用设置里当前启用的模型读全文并写回反馈；
//    没有模型 / 请求失败 / 空返回 → 文档原样保留，显示原因可重试；修改文档后旧反馈标为「可能过时」。
Item {
    id: root

    property string page: "list"       // list | detail | edit
    property int editId: 0
    property string draftTitle: ""
    property int draftKind: 0          // 0 阶段目标 / 1 展望目标
    // v0.30.1（用户拍板）：「展望目标」像「AI 生成建议」一样只在 GUI 收起，后端代码与库里数据原样保留。
    // 新建/编辑不再提供展望类型；列表只显示阶段目标（库里已有的展望目标文档仍在 Goals.documents 与库中，不删不迁移）。
    readonly property var stageDocuments: {
        var out = []
        var docs = Goals.documents
        for (var i = 0; i < docs.length; ++i) {
            if (docs[i].kind === 0 || (docs[i].kind === undefined && docs[i].kindLabel === "阶段目标"))
                out.push(docs[i])
        }
        return out
    }
    property string draftContent: ""
    property string draftSource: ""
    property string fileMessage: ""
    property bool fileMessageIsError: false
    property bool deleteArmed: false
    property bool archiveArmed: false  // v0.21（A2）：手动归档两步确认
    // v0.14：建议任务的逐条勾选状态（保存选中下标数组，默认全选；建议变化时重置为全选）。
    property var selectedSuggestionIdx: []
    // v0.21（B2）：差分卡逐条勾选（存 diffItems 的 idx；默认全选可改项）。
    property var diffSelectedIdx: []
    property int _diffSerial: -1
    property string diffSelectedEcho: JSON.stringify(root.diffSelectedIdx)
    property int _lastSelectedDoc: 0
    // v0.14：上次见过的建议批次（Goals.suggestionSerial）；批次变了→把勾选重置为全选。
    property int _suggestionSerial: -1
    // v0.17：AI 过目给出任务建议后，先问「是否使用 AI 辅助制定任务」，用户同意才显示建议卡（不直接让用户挑）。
    property bool aiTaskAssistApproved: false
    // v0.18：完成标准「自定义」编辑区状态。
    property bool editingCriteria: false
    property string criteriaDraft: ""
    // v0.25：手动时间节点编辑表单（保存时直接读控件值，不存第二份草稿）。
    property bool editingTimeNode: false
    property var calendarChoices: []

    function beginTimeNodeEdit() {
        timeKindCombo.currentIndex = Goals.selectedTimeKind === "exam" ? 2
                                     : (Goals.selectedTimeKind === "checkpoint" ? 1 : 0)
        timeDateInput.text = Goals.selectedTimeDate
        var choices = [{label: "从日历选一个日期填入…", iso: ""}]
        var evs = ImportantDates.events || []
        for (var i = 0; i < evs.length; ++i) {
            choices.push({label: (evs[i].title || "") + "（" + (evs[i].date || "") + "）", iso: evs[i].date || ""})
        }
        root.calendarChoices = choices
        timeCalCombo.currentIndex = 0
        root.editingTimeNode = true
    }
    function applyCalendarChoice(i) {
        if (i > 0 && i < root.calendarChoices.length)
            timeDateInput.text = root.calendarChoices[i].iso
    }
    function saveTimeNodeForm() {
        var k = timeKindCombo.currentIndex === 2 ? "exam"
                : (timeKindCombo.currentIndex === 1 ? "checkpoint" : "none")
        if (Goals.setTimeNode(k, timeDateInput.text))
            root.editingTimeNode = false
    }
    function beginEditCriteria() {
        root.criteriaDraft = (Goals.stageCompletion.criteria || []).join("\n")
        root.editingCriteria = true
    }
    // v0.16（仿 DSH「向用户提问」）：每题 selected 是标签数组（单选也存数组），custom 是「其他」自由文本。
    property var stageSelected: ({})
    property var stageCustom: ({})
    property int _stageBatch: -1
    // 回归探针：var 通知是否生效（绑定重算→echo 变化）。
    property string stageSelectedEcho: JSON.stringify(root.stageSelected)
    property string stageCustomEcho: JSON.stringify(root.stageCustom)
    // 默认选「推荐」项（DSH 约定：label 末尾带「（推荐）」，VM 已剥离并标 recommended）。
    function resetStageAnswers() {
        var sel = {}
        var cus = {}
        var qs = Goals.stageQuestions
        var saved = Goals.stageSavedAnswers || {}
        for (var i = 0; i < qs.length; ++i) {
            var qid = qs[i].id
            // v0.19：已存过答案（含重开/重答）→ 用存下来的；没存过才默认选推荐项。
            if (saved[qid] !== undefined) {
                var sv = saved[qid] || {}
                sel[i] = (sv.selected || []).slice()
                cus[i] = sv.custom || ""
                continue
            }
            var recs = []
            var opts = qs[i].options || []
            for (var j = 0; j < opts.length; ++j) {
                if (opts[j].recommended === true) {
                    recs.push(opts[j].label)
                    if (qs[i].multiSelect !== true)
                        break
                }
            }
            sel[i] = recs
            cus[i] = ""
        }
        root.stageSelected = sel
        root.stageCustom = cus
    }
    function stageIsSelected(qi, label) {
        var arr = root.stageSelected[qi] || []
        return arr.indexOf(label) >= 0
    }
    function toggleStageOption(qi, label, multi) {
        var arr = (root.stageSelected[qi] || []).slice()
        var at = arr.indexOf(label)
        if (multi) {
            if (at >= 0) arr.splice(at, 1)
            else arr.push(label)
        } else {
            if (at >= 0) arr = []
            else arr = [label]
        }
        var m = {}
        for (var k in root.stageSelected) m[k] = root.stageSelected[k]
        m[qi] = arr
        root.stageSelected = m
        var qs = Goals.stageQuestions
        if (qs[qi] !== undefined)
            Goals.saveStageAnswer(qs[qi].id, arr, root.stageCustom[qi] || "")
    }
    function setStageCustom(qi, val) {
        var m = {}
        for (var k in root.stageCustom) m[k] = root.stageCustom[k]
        m[qi] = val
        root.stageCustom = m
        var qs = Goals.stageQuestions
        if (qs[qi] !== undefined)
            Goals.saveStageAnswer(qs[qi].id, root.stageSelected[qi] || [], val)
    }
    function clearStageAnswer(qi) {
        var m = {}
        for (var k in root.stageSelected) m[k] = root.stageSelected[k]
        m[qi] = []
        root.stageSelected = m
        root.setStageCustom(qi, "")
        var qs = Goals.stageQuestions
        if (qs[qi] !== undefined)
            Goals.saveStageAnswer(qs[qi].id, [], "")
    }
    function submitStageAnswers() {
        var m = {}
        var qs = Goals.stageQuestions
        for (var i = 0; i < qs.length; ++i) {
            var qid = qs[i].id
            m[qid] = { selected: (root.stageSelected[i] || []).slice(), custom: root.stageCustom[i] || "" }
        }
        return Goals.submitStageAnswers(m)
    }
    // v0.16：每换一批提问（新的 flow）→ 重置为默认选推荐项。
    function resetStageAnswersIfNeeded() {
        var key = Goals.stageFlowState === "questions" ? (Goals.selectedId * 100 + Goals.stageQuestions.length) : -1
        if (key !== root._stageBatch) {
            root._stageBatch = key
            if (key >= 0)
                root.resetStageAnswers()
        }
    }

    function resetSuggestionSelection() {
        var arr = []
        var n = Goals.selectedSuggestedTasks.length
        for (var i = 0; i < n; ++i)
            arr.push(i)
        root.selectedSuggestionIdx = arr
    }
    // v0.17：AI 辅助制定任务的同意门。
    function acceptAiTaskAssist() {
        root.aiTaskAssistApproved = true
        root.resetSuggestionSelection()
    }
    function declineAiTaskAssist() {
        root.aiTaskAssistApproved = false
        Goals.discardSuggestedTasks()
    }
    function clearSuggestionSelection() {
        root.selectedSuggestionIdx = []
    }
    function toggleSuggestionIdx(idx) {
        var arr = root.selectedSuggestionIdx.slice()
        var at = arr.indexOf(idx)
        if (at >= 0)
            arr.splice(at, 1)
        else
            arr.push(idx)
        arr.sort(function(a, b) { return a - b })
        root.selectedSuggestionIdx = arr
    }
    function isSuggestionSelected(idx) {
        return root.selectedSuggestionIdx.indexOf(idx) >= 0
    }
    // v0.21（B2）：差分卡勾选（只对 selectable 的项；保留项不参与）。
    function resetDiffSelection() {
        var arr = []
        var items = Goals.diffItems || []
        for (var i = 0; i < items.length; ++i) {
            if (items[i].selectable === true)
                arr.push(items[i].idx)
        }
        root.diffSelectedIdx = arr
    }
    function isDiffSelected(idx) {
        return root.diffSelectedIdx.indexOf(idx) >= 0
    }
    function toggleDiffIdx(idx) {
        var arr = root.diffSelectedIdx.slice()
        var at = arr.indexOf(idx)
        if (at >= 0)
            arr.splice(at, 1)
        else
            arr.push(idx)
        arr.sort(function (a, b) { return a - b })
        root.diffSelectedIdx = arr
    }
    function applyDiff() {
        var arr = root.diffSelectedIdx.slice()
        arr.sort(function (a, b) { return a - b })
        Goals.applyDiffSelected(arr)
    }
    function selectedSuggestionCount() {
        return root.selectedSuggestionIdx.length
    }
    // v0.14：按当前勾选采用建议任务（供 QML 按钮与界面回归共用）。
    function adoptSelectedSuggestions() {
        var arr = root.selectedSuggestionIdx.slice()
        arr.sort(function(a, b) { return a - b })
        var adopted = Goals.adoptSuggestedTasks(arr)
        if (adopted > 0)
            root.selectedSuggestionIdx = []
        return adopted
    }

    component KindBadge: Rectangle {
        property string kindText: ""
        property int kindValue: 0
        implicitWidth: badgeText.implicitWidth + 20
        implicitHeight: 22
        radius: 11
        color: kindValue === 1 ? "#F5EFE1" : Theme.accentSoft
        Text {
            id: badgeText
            anchors.centerIn: parent
            text: parent.kindText
            color: parent.kindValue === 1 ? "#7B5B1B" : Theme.accent
            font.pixelSize: 11
            font.weight: Font.DemiBold
        }
    }

    function startNew() {
        Goals.clearMessages()
        root.editId = 0
        root.draftTitle = ""
        root.draftKind = 0
        kindCombo.currentIndex = 0
        root.draftContent = ""
        root.draftSource = ""
        root.fileMessage = ""
        root.fileMessageIsError = false
        root.deleteArmed = false
        root.archiveArmed = false
        root.page = "edit"
        titleInput.text = ""
        contentInput.text = ""
        // 新建页没有标题输入框：直接聚焦正文。
        Qt.callLater(function() { contentInput.forceActiveFocus() })
    }

    function startEdit() {
        if (!Goals.hasSelection || Goals.selectedKind !== 0)
            return // v0.30.1：展望目标不在界面开放编辑
        Goals.clearMessages()
        root.editId = Goals.selectedId
        root.draftTitle = Goals.selectedTitle
        root.draftKind = 0
        kindCombo.currentIndex = 0
        root.draftContent = Goals.selectedContent
        root.draftSource = Goals.selectedSourceName
        root.fileMessage = ""
        root.fileMessageIsError = false
        root.deleteArmed = false
        root.archiveArmed = false
        root.page = "edit"
        titleInput.text = root.draftTitle
        contentInput.text = root.draftContent
        Qt.callLater(function() { titleInput.forceActiveFocus() })
    }

    // v0.14：新建页不再让用户先写标题——用户只写正文 → 保存 → AI 读完生成标题（用户可在详情页修改）。
    // 保存时标题留空：GoalViewModel 会用正文第一行当占位标题（titleGenerated=true），
    // 保存后自动进入详情页；用户点「让 AI 生成标题并阅读」让 AI 读全文、出反馈、生成正式标题与当前周期任务建议。
    function applyAiTitle() {
        // AI 生成的标题：写进标题输入框与草稿，用户可继续改（只在可编辑时）。
        if (!titleInput.editable)
            return
        titleInput.text = Goals.selectedTitle
        root.draftTitle = titleInput.text
        root.draftContent = contentInput.text
        root.draftSource = Goals.selectedSourceName
        root.editId = Goals.selectedId
        root.draftKind = Goals.selectedKind
        kindCombo.currentIndex = (Goals.selectedKind === 1 ? 1 : 0)
        titleInput.forceActiveFocus()
        titleInput.cursorPosition = titleInput.text.length
    }

    function cancelEdit() {
        Goals.clearMessages()
        root.fileMessage = ""
        root.fileMessageIsError = false
        root.deleteArmed = false
        root.archiveArmed = false
        if (root.editId > 0)
            root.page = "detail"
        else
            root.page = "list"
    }

    function saveDraft() {
        root.fileMessage = ""
        root.fileMessageIsError = false
        // 输入法可能还有未提交的组合段（preedit）：先提交，再直接读输入框当前文字，
        // 避免只依赖 onTextEdited 缓存而漏掉最后一段拼音/候选字。
        Qt.inputMethod.commit()
        root.draftTitle = titleInput.text
        root.draftContent = contentInput.text
        if (Goals.saveDocument(root.editId, root.draftTitle, (root.editId > 0 ? root.draftKind : 0),
                                root.draftContent, root.draftSource)) {
            root.page = "detail"
            root.deleteArmed = false
            root.archiveArmed = false
        }
    }

    function openDocument(id) {
        if (Goals.selectDocument(id)) {
            root.page = "detail"
            root.deleteArmed = false
            root.archiveArmed = false
            root.fileMessage = ""
            root.resetSuggestionSelection() // 换文档：建议勾选重置为全选当前文档的建议
        }
    }

    function goList() {
        root.page = "list"
        root.deleteArmed = false
        root.archiveArmed = false
        root.fileMessage = ""
        Goals.clearSelection()
    }

    function confirmDelete() {
        if (Goals.removeDocument(Goals.selectedId)) {
            root.page = "list"
            root.deleteArmed = false
        }
    }

    // v0.21（A2）：手动归档 → 立即归档进「记忆」；成功后该目标从列表消失（onChanged 会切回 list）。
    function confirmArchive() {
        if (Goals.archiveSelected()) {
            root.archiveArmed = false
            root.page = "list"
        }
    }

    function importFile(filePath) {
        Goals.clearMessages()
        var result = Goals.readDocumentFile(filePath)
        if (!result.ok) {
            root.fileMessage = result.error || "导入失败"
            root.fileMessageIsError = true
            return
        }
        // 从列表/详情导入 = 新建一份；在编辑页导入 = 替换当前草稿（保存后才会写库）。
        if (root.page !== "edit")
            root.startNew()
        root.draftContent = result.content
        root.draftSource = result.fileName
        contentInput.text = result.content
        if (root.editId === 0) {
            // 新建（含从列表/详情导入）：标题不预填文件名——留给 AI 读完后生成（用户之后仍可改）。
            root.draftTitle = ""
            titleInput.text = ""
            root.fileMessage = "已导入「" + result.fileName + "」，共 " + result.charCount
                    + " 字，检查好后点「保存文档」"
        } else {
            // 编辑已有文档时导入：只替换正文与来源，原标题保持不变（要改标题在编辑页上方改）。
            root.fileMessage = "已用「" + result.fileName + "」替换正文（共 " + result.charCount
                    + " 字，标题不变，点「保存文档」生效"
        }
        root.fileMessageIsError = false
        root.page = "edit"
    }

    // 开发/截图用：--ui-goal-page=detail|edit|new + --ui-goal-id=N（只影响启动时进入哪个画面）。
    Component.onCompleted: {
        if (typeof initialGoalId !== "undefined" && initialGoalId > 0) {
            if (Goals.selectDocument(initialGoalId)) {
                root.page = "detail"
                if (typeof initialGoalPage !== "undefined" && initialGoalPage === "edit")
                    root.startEdit()
            }
        } else if (typeof initialGoalPage !== "undefined" && initialGoalPage === "new") {
            root.startNew()
        } else if (typeof initialGoalPage !== "undefined" && initialGoalPage === "list") {
            root.page = "list"
        }
        // 开发/截图用：--ui-goal-open-combo 打开类型下拉（配合 --ui-goal-page=edit|new 截图核对）
        if (Qt.application.arguments.indexOf("--ui-goal-open-combo") >= 0) {
            Qt.callLater(function() { kindCombo.popup.open() })
        }
    }

    Connections {
        target: Goals
        function onChanged() {
            if (root.page === "detail" && !Goals.hasSelection)
                root.page = "list"
            // 编辑页只关心“正在编辑的那份文档还在不在”，不能用 hasSelection（它看的是 selectedId）：
            // 新建草稿时 selectedId 可能还停在旧文档上，旧文档被外部删掉不应把新草稿页踢回列表。
            if (root.page === "edit" && root.editId > 0 && !root.docExists(root.editId))
                root.page = "list"
            // 选中的文档变了 → 重置为全选（避免把 A 文档的勾选状态带到 B 文档）。
            if (root._lastSelectedDoc !== Goals.selectedId) {
                root._lastSelectedDoc = Goals.selectedId
                root._suggestionSerial = Goals.suggestionSerial
                root._diffSerial = Goals.diffSerial
                root.aiTaskAssistApproved = false
                root.editingCriteria = false
                root.resetSuggestionSelection()
                root.resetDiffSelection()
                return
            }
            // 建议换了一批（新的 AI 读取完成 / 采用 / 忽略 / 作废 / 删除文档）→ 重置为全选。
            // 用 VM 的 suggestionSerial（每变更一次 +1），不用长度/时间：同一分钟内重新读取也会重置；
            // 用户手工取消勾选不会改 serial，所以不会被误重置。
            if (root._suggestionSerial !== Goals.suggestionSerial) {
                root._suggestionSerial = Goals.suggestionSerial
                root.aiTaskAssistApproved = false   // 新一批建议 → 重新征求「是否使用 AI 辅助制定任务」
                root.resetSuggestionSelection()
            }
            if (root._diffSerial !== Goals.diffSerial) {
                root._diffSerial = Goals.diffSerial
                root.resetDiffSelection()
            }
            root.resetStageAnswersIfNeeded()
        }
    }

    function docExists(id) {
        var docs = Goals.documents
        for (var i = 0; i < docs.length; ++i) {
            if (docs[i].id === id)
                return true
        }
        return false
    }

    // 极轻的卡片阴影（与任务/复盘/日历同一套外观）。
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

        Item {
            anchors.fill: parent
            anchors.margins: 22

            // ─────────────────────────── 列表 ───────────────────────────
            ColumnLayout {
                anchors.fill: parent
                visible: root.page === "list"
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Text {
                        text: "目标文档"
                        color: Theme.ink
                        font.pixelSize: 20
                        font.weight: Font.DemiBold
                    }
                    Text {
                        visible: root.stageDocuments.length > 0
                        text: root.stageDocuments.length + " 份"
                        color: Theme.inkFaint
                        font.pixelSize: 12
                        Layout.alignment: Qt.AlignVCenter
                    }
                    Item { Layout.fillWidth: true }
                    PoseButton {
                        text: "导入文档…"
                        variant: "soft"
                        enabled: !Goals.reviewing
                        onClicked: {
                            root.fileMessage = ""
                            root.fileMessageIsError = false
                            importDialog.open()
                        }
                    }
                    PoseButton {
                        text: "＋ 新建目标"
                        variant: "primary"
                        enabled: !Goals.reviewing
                        onClicked: root.startNew()
                    }
                }

                Text {
                    Layout.fillWidth: true
                    text: "写下一份阶段目标，存在本机，保存后可以让 AI 看一看"
                    color: Theme.inkSoft
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }

                Text {
                    Layout.fillWidth: true
                    visible: Goals.error.length > 0
                    text: Goals.error
                    color: Theme.danger
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }
                Text {
                    Layout.fillWidth: true
                    visible: Goals.notice.length > 0
                    text: Goals.notice
                    color: Theme.accent
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }
                Text {
                    Layout.fillWidth: true
                    visible: root.fileMessage.length > 0
                    text: root.fileMessage
                    color: root.fileMessageIsError ? Theme.danger : Theme.accent
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    ColumnLayout {
                        visible: root.stageDocuments.length === 0
                        anchors.centerIn: parent
                        width: Math.min(560, parent.width - 20)
                        spacing: 8

                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: "还没有目标文档"
                            color: Theme.ink
                            font.pixelSize: 20
                            font.weight: Font.DemiBold
                        }
                        Text {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            text: "写下你的阶段目标，或者导入文档\n支持 .txt / .md / .docx，保存后可以让 AI 看看"
                            color: Theme.inkSoft
                            font.pixelSize: 13
                            lineHeight: 1.4
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }
                    }

                    ListView {
                        id: docsList
                        objectName: "goalStageListView"
                        anchors.fill: parent
                        visible: root.stageDocuments.length > 0
                        clip: true
                        spacing: 10
                        model: root.stageDocuments
                        boundsBehavior: Flickable.StopAtBounds
                        flickableDirection: Flickable.VerticalFlick

                        ScrollBar.vertical: ScrollBar {
                            policy: docsList.contentHeight > docsList.height
                                    ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                            width: 8
                        }

                        delegate: Rectangle {
                            id: docCard

                            width: docsList.width - 18
                            height: cardColumn.implicitHeight + 26
                            radius: 14
                            color: docMouse.containsMouse ? Theme.accentTint : "#FFFFFF"
                            border.width: 1
                            border.color: docMouse.containsMouse ? "#BFD8CE" : Theme.line

                            ColumnLayout {
                                id: cardColumn
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 16
                                anchors.rightMargin: 16
                                anchors.topMargin: 13
                                spacing: 6

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 10

                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.title
                                        color: Theme.ink
                                        font.pixelSize: 17
                                        font.weight: Font.DemiBold
                                        wrapMode: Text.Wrap
                                        maximumLineCount: 2
                                        elide: Text.ElideRight
                                        textFormat: Text.PlainText
                                    }
                                    KindBadge {
                                        kindText: modelData.kindLabel
                                        kindValue: modelData.kind
                                        Layout.alignment: Qt.AlignTop
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.summary
                                    color: Theme.inkSoft
                                    font.pixelSize: 13
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 2
                                    elide: Text.ElideRight
                                    textFormat: Text.PlainText
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    Text {
                                        text: "更新于 " + modelData.updatedLabel
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        visible: modelData.sourceName.length > 0
                                        text: "· 导入自 " + modelData.sourceName
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                        Layout.maximumWidth: 220
                                        textFormat: Text.PlainText
                                    }
                                    Item { Layout.fillWidth: true }
                                    Text {
                                        visible: modelData.completed === true
                                        text: "已完成"
                                        color: Theme.accent
                                        font.pixelSize: 11
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        visible: modelData.reviewing
                                        text: "AI 正在过目…"
                                        color: Theme.accent
                                        font.pixelSize: 11
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        // v0.20：不再显示“可能过时”——改了目标会自动按新内容重新过目。
                                        visible: !modelData.reviewing && modelData.hasReview
                                        text: "AI 已过目"
                                        color: Theme.accent
                                        font.pixelSize: 11
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        visible: !modelData.reviewing && !modelData.hasReview
                                        text: "还没让 AI 看过"
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                    }
                                    // v0.14：这份文档还有「待决定」的 AI 任务建议。
                                    // v0.30：AI 生成任务建议在界面收起（后端保留），列表不再显示这个徽标。
                                    Text {
                                        visible: false
                                        text: "· " + modelData.pendingSuggestions + " 条任务建议待决定"
                                        color: Theme.accent
                                        font.pixelSize: 11
                                        font.weight: Font.DemiBold
                                        textFormat: Text.PlainText
                                    }
                                }
                            }

                            MouseArea {
                                id: docMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.openDocument(modelData.id)
                            }
                        }
                    }
                }

                // v0.21（A1）：记忆不给用户看 → 只留文字提示，不再有「去记忆看」入口。
                RowLayout {
                    Layout.fillWidth: true
                    visible: Goals.archivedCount > 0
                    spacing: 8

                    Text {
                        Layout.fillWidth: true
                        text: "已归档 " + Goals.archivedCount + " 个到期目标"
                        color: Theme.inkFaint
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                    }
                }
            }

            // ─────────────────────────── 详情 ───────────────────────────
            ColumnLayout {
                anchors.fill: parent
                visible: root.page === "detail"
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    PoseButton {
                        text: "← 全部目标"
                        variant: "text"
                        onClicked: root.goList()
                    }
                    Item { Layout.fillWidth: true }
                    // v0.21（A2）：手动归档（两步确认）——阶段目标；归档后从列表消失、内容和标准进「记忆」。
                    PoseButton {
                        objectName: "archiveGoalButton"
                        visible: Goals.selectedKind === 0
                        text: "归档"
                        variant: "soft"
                        enabled: !Goals.reviewing
                        onClicked: {
                            root.deleteArmed = false
                            root.archiveArmed = !root.archiveArmed
                        }
                    }
                    PoseButton {
                        text: "编辑"
                        variant: "soft"
                        enabled: !Goals.reviewing
                        onClicked: root.startEdit()
                    }
                    PoseButton {
                        text: "删除"
                        variant: "text"
                        foreground: Theme.danger
                        enabled: !Goals.reviewing
                        onClicked: {
                            root.archiveArmed = false
                            root.deleteArmed = !root.deleteArmed
                        }
                    }
                }

                // v0.21（A2）：手动归档确认条
                Rectangle {
                    Layout.fillWidth: true
                    visible: root.archiveArmed
                    implicitHeight: 42
                    radius: 10
                    color: "#FBF4E4"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 8
                        spacing: 8

                        Text {
                            Layout.fillWidth: true
                            text: "归档后收进「归档目标」里，这里不能再打开修改"
                            color: "#7A5A16"
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }
                        PoseButton {
                            text: "取消"
                            variant: "soft"
                            onClicked: root.archiveArmed = false
                        }
                        PoseButton {
                            objectName: "confirmArchiveButton"
                            text: "确认归档"
                            variant: "soft"
                            onClicked: root.confirmArchive()
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    visible: root.deleteArmed
                    implicitHeight: 42
                    radius: 10
                    color: "#FBEFEB"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 8
                        spacing: 8

                        Text {
                            Layout.fillWidth: true
                            text: "删掉后找不回来，这份文档和 AI 反馈都会清掉"
                            color: Theme.danger
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }
                        PoseButton {
                            text: "取消"
                            variant: "soft"
                            onClicked: root.deleteArmed = false
                        }
                        PoseButton {
                            text: "确认删除"
                            variant: "soft"
                            foreground: Theme.danger
                            onClicked: root.confirmDelete()
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: Goals.error.length > 0
                    text: Goals.error
                    color: Theme.danger
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }
                Text {
                    Layout.fillWidth: true
                    visible: Goals.notice.length > 0
                    text: Goals.notice
                    color: Theme.accent
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }

                Flickable {
                    id: detailFlick
                    objectName: "goalDetailFlick"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: width
                    contentHeight: detailColumn.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.VerticalFlick
                    interactive: contentHeight > height

                    ScrollBar.vertical: ScrollBar {
                        policy: detailFlick.contentHeight > detailFlick.height
                                ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                        width: 8
                    }

                    ColumnLayout {
                        id: detailColumn
                        width: detailFlick.width - 18
                        spacing: 8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Text {
                                Layout.fillWidth: true
                                text: Goals.selectedTitle
                                color: Theme.ink
                                font.pixelSize: 24
                                font.weight: Font.DemiBold
                                wrapMode: Text.Wrap
                                textFormat: Text.PlainText
                            }
                            KindBadge {
                                kindText: Goals.selectedKindLabel
                                kindValue: Goals.selectedKind
                                Layout.alignment: Qt.AlignTop
                            }
                        }

                        // v0.14：标题是 AI 生成、还没经用户确认时，给个轻提示 + 一键修改。
                        RowLayout {
                            Layout.fillWidth: true
                            visible: Goals.selectedTitleGenerated
                            spacing: 8

                            Text {
                                text: "标题是 AI 起的，你可以改"
                                color: Theme.accent
                                font.pixelSize: 12
                                textFormat: Text.PlainText
                            }
                            PoseButton {
                                text: "修改标题"
                                variant: "text"
                                enabled: !Goals.reviewing
                                onClicked: root.startEdit()
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: Goals.selectedCompleted
                            spacing: 8
                            Rectangle {
                                implicitWidth: doneTxt.implicitWidth + 18
                                implicitHeight: 26
                                radius: 13
                                color: "#E7F1EA"
                                border.width: 1
                                border.color: "#BFD8CE"
                                Text {
                                    id: doneTxt
                                    anchors.centerIn: parent
                                    text: "✓ 本阶段已完成 · " + Goals.selectedCompletedLabel
                                    color: Theme.accent
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                }
                            }
                        }

                        // v0.25：新目标撞已归档「重新来过 / 增强」提问卡（搭 AI 过目同一次请求判出，落库重开也在）。
                        Rectangle {
                            objectName: "similarGoalCard"
                            visible: (Goals.selectedSimilarPrompt.archiveId || 0) > 0
                            Layout.fillWidth: true
                            implicitHeight: similarCol.implicitHeight + 28
                            radius: 14
                            color: "#FBF6E8"
                            border.width: 1
                            border.color: "#E3CFA0"

                            ColumnLayout {
                                id: similarCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 14
                                spacing: 8

                                Text {
                                    Layout.fillWidth: true
                                    text: "这份目标和已归档的《…》挺像的".replace("《…》", "《" + (Goals.selectedSimilarPrompt.title || "") + "》")
                                    color: Theme.ink
                                    font.pixelSize: 16
                                    font.weight: Font.DemiBold
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                Text {
                                    visible: (Goals.selectedSimilarPrompt.reason || "").length > 0
                                    Layout.fillWidth: true
                                    text: "相似原因：" + (Goals.selectedSimilarPrompt.reason || "")
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: "想从头再来，还是参考旧目标接着做？"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    PoseButton {
                                        objectName: "similarRestartButton"
                                        text: "重新来过"
                                        variant: "primary"
                                        enabled: !Goals.reviewing
                                        onClicked: Goals.chooseSimilarRestart()
                                    }
                                    PoseButton {
                                        objectName: "similarEnhanceButton"
                                        text: "增强（参考旧目标）"
                                        variant: "soft"
                                        enabled: !Goals.reviewing
                                        onClicked: Goals.openEnhancePreview()
                                    }
                                    PoseButton {
                                        objectName: "similarDismissButton"
                                        text: "不用，这是新目标"
                                        variant: "text"
                                        enabled: !Goals.reviewing
                                        onClicked: Goals.dismissSimilarGoal()
                                    }
                                }
                            }
                        }

                        // 「增强」确认预览：只把旧正文/标准/问答并入背景参考，不改当前目标正文。
                        Rectangle {
                            objectName: "enhancePreviewCard"
                            visible: Goals.hasEnhancePreview
                            Layout.fillWidth: true
                            implicitHeight: enhanceCol.implicitHeight + 28
                            radius: 14
                            color: "#F2F7F4"
                            border.width: 1
                            border.color: "#CFE0D8"

                            ColumnLayout {
                                id: enhanceCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 14
                                spacing: 8

                                Text {
                                    Layout.fillWidth: true
                                    text: "确认把旧目标并入参考？"
                                    color: Theme.ink
                                    font.pixelSize: 15
                                    font.weight: Font.DemiBold
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: "只给 AI 当参考，不改你现在写的正文，也不动旧目标"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                                Flickable {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Math.min(170, previewInner.implicitHeight)
                                    clip: true
                                    contentWidth: width
                                    contentHeight: previewInner.implicitHeight
                                    Text {
                                        id: previewInner
                                        width: parent.width - 10
                                        text: Goals.enhancePreviewText
                                        textFormat: Text.PlainText
                                        color: Theme.ink
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }
                                    ScrollBar.vertical: ScrollBar {
                                        policy: previewInner.implicitHeight > 170 ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
                                    }
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    PoseButton {
                                        objectName: "confirmEnhanceButton"
                                        text: "确认并入参考"
                                        variant: "primary"
                                        enabled: !Goals.reviewing
                                        onClicked: Goals.confirmEnhance()
                                    }
                                    PoseButton {
                                        objectName: "cancelEnhanceButton"
                                        text: "先看看，取消"
                                        variant: "soft"
                                        onClicked: Goals.cancelEnhancePreview()
                                    }
                                }
                            }
                        }

                        // 已并入参考的小卡（可移除）
                        Rectangle {
                            objectName: "goalReferenceCard"
                            visible: Goals.selectedReferenceText.length > 0
                            Layout.fillWidth: true
                            implicitHeight: refRow.implicitHeight + 22
                            radius: 12
                            color: "#F6F4EE"
                            border.width: 1
                            border.color: Theme.line

                            RowLayout {
                                id: refRow
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                spacing: 8
                                Text {
                                    Layout.fillWidth: true
                                    text: "已带上旧目标的参考，过目和判定标准时都会给 AI 看"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                                PoseButton {
                                    objectName: "removeReferenceButton"
                                    text: "移除参考"
                                    variant: "text"
                                    enabled: !Goals.reviewing
                                    onClicked: Goals.removeSelectedReference()
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                text: "更新于 " + Goals.selectedUpdatedLabel
                                color: Theme.inkFaint
                                font.pixelSize: 12
                            }
                            Text {
                                text: "· " + Goals.selectedCharCount + " 字"
                                color: Theme.inkFaint
                                font.pixelSize: 12
                            }
                            Text {
                                visible: Goals.selectedSourceName.length > 0
                                text: "· 导入自 " + Goals.selectedSourceName
                                color: Theme.inkFaint
                                font.pixelSize: 12
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                textFormat: Text.PlainText
                            }
                            Item {
                                visible: Goals.selectedSourceName.length === 0
                                Layout.fillWidth: true
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            height: 1
                            color: Theme.line
                        }

                        Text {
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            Layout.bottomMargin: 6
                            text: Goals.selectedContent
                            color: Theme.ink
                            font.pixelSize: 15
                            lineHeight: 1.45
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.topMargin: 6
                            height: 1
                            color: Theme.line
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            spacing: 10

                            Text {
                                text: "AI 过目"
                                color: Theme.ink
                                font.pixelSize: 18
                                font.weight: Font.DemiBold
                            }
                            Item { Layout.fillWidth: true }
                            PoseButton {
                                text: Goals.selectedReviewing
                                      ? "AI 正在过目…"
                                      : (Goals.selectedHasReview ? "重新让 AI 过目"
                                                                 : (Goals.selectedTitleGenerated ? "让 AI 生成标题并阅读" : "让 AI 过目"))
                                variant: "primary"
                                enabled: !Goals.reviewing
                                onClicked: Goals.requestReview(Goals.selectedId)
                            }
                            // v0.15：阶段目标先让 AI 判定「怎样算完成」并提问，确认后才给任务。
                            PoseButton {
                                visible: Goals.selectedKind === 0 && !Goals.selectedCompleted
                                objectName: "stageCompletionButton"
                                text: Goals.selectedReviewing ? "AI 正在读取…" : "判定完成标准（AI 提问）"
                                variant: "soft"
                                enabled: !Goals.reviewing
                                onClicked: {
                                    // 重置旧答案（stageSelected/stageCustom）；新一批问题到达时 onChanged 会按推荐项重新预选。
                                    root.resetStageAnswers()
                                    root._stageBatch = -1
                                    Goals.requestStageCompletion(Goals.selectedId)
                                }
                            }
                            // v0.18：没有完成标准卡时，也允许用户直接确认本阶段已完成（空标准/无标准由用户自己负责）。
                            PoseButton {
                                visible: Goals.selectedKind === 0 && !Goals.selectedCompleted && !Goals.stageHasCompletion
                                objectName: "markStageCompleteTopButton"
                                text: "✓ 标记本阶段已完成"
                                variant: "soft"
                                enabled: !Goals.reviewing
                                onClicked: Goals.completeStage()
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: Goals.selectedHasReview
                            text: Goals.selectedAiModelLabel + " · " + Goals.selectedAiReviewedLabel
                            color: Theme.inkFaint
                            font.pixelSize: 12
                            textFormat: Text.PlainText
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: Goals.selectedReviewing
                            spacing: 8

                            Rectangle {
                                width: 8
                                height: 8
                                radius: 4
                                color: Theme.accent
                                Layout.alignment: Qt.AlignVCenter
                                SequentialAnimation on opacity {
                                    running: Goals.selectedReviewing
                                    loops: Animation.Infinite
                                    NumberAnimation { to: 0.25; duration: 600 }
                                    NumberAnimation { to: 1.0; duration: 600 }
                                }
                            }
                            Text {
                                text: "AI 正在阅读这份目标文档，请稍候…"
                                color: Theme.ink
                                font.pixelSize: 13
                                Layout.alignment: Qt.AlignVCenter
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: Goals.selectedHasReview
                            text: Goals.selectedAiReview
                            color: Theme.ink
                            font.pixelSize: 14
                            lineHeight: 1.45
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: !Goals.selectedHasReview && !Goals.selectedReviewing
                            text: Goals.selectedTitleGenerated
                                  ? "点上方「让 AI 生成标题并阅读」，让 AI 起标题并写反馈"
                                  : "还没让 AI 看过这份文档"
                            color: Theme.inkSoft
                            font.pixelSize: 13
                            wrapMode: Text.Wrap
                        }

                        // v0.16（仿 DSH「向用户提问」）：每题 = header 短标签 + 问题 + 选项卡（label + description + 推荐）
                        // + 多选/单选 + 「其他/补充」自由输入 + 跳过这题。答完点提交才让 AI 出标准与任务。
                        Rectangle {
                            Layout.fillWidth: true
                            visible: Goals.stageHasQuestions && Goals.selectedKind === 0
                            implicitHeight: questionColumn.implicitHeight + 28
                            radius: 12
                            color: "#FFF9EC"
                            border.width: 1
                            border.color: "#E4D3A8"

                            ColumnLayout {
                                id: questionColumn
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 12
                                spacing: 12

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Text {
                                        text: "AI 想先确认几件事"
                                        color: Theme.ink
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        text: "共 " + Goals.stageQuestions.length + " 题 · 答完才会生成标准与任务"
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                        Layout.alignment: Qt.AlignVCenter
                                    }
                                    Item { Layout.fillWidth: true }
                                }

                                Repeater {
                                    model: Goals.stageQuestions
                                    delegate: ColumnLayout {
                                        id: qItem
                                        property int qIndex: index
                                        property var qOptions: modelData.options || []
                                        property string qHeader: modelData.header || ""
                                        property bool qMulti: modelData.multiSelect === true
                                        Layout.fillWidth: true
                                        spacing: 6

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            Rectangle {
                                                visible: qItem.qHeader.length > 0
                                                implicitWidth: hdrTxt.implicitWidth + 14
                                                implicitHeight: 22
                                                radius: 6
                                                color: "#F1E3BF"
                                                Text {
                                                    id: hdrTxt
                                                    anchors.centerIn: parent
                                                    text: qItem.qHeader
                                                    color: "#6B5320"
                                                    font.pixelSize: 11
                                                    font.weight: Font.DemiBold
                                                    textFormat: Text.PlainText
                                                }
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                text: (qItem.qIndex + 1) + ". " + modelData.question
                                                color: Theme.ink
                                                font.pixelSize: 14
                                                font.weight: Font.DemiBold
                                                wrapMode: Text.Wrap
                                                textFormat: Text.PlainText
                                            }
                                        }

                                        Repeater {
                                            model: qItem.qOptions
                                            delegate: Rectangle {
                                                id: optRow
                                                property bool selected: root.stageIsSelected(qItem.qIndex, modelData.label)
                                                Layout.fillWidth: true
                                                implicitHeight: optBody.implicitHeight + 16
                                                radius: 9
                                                color: optRow.selected ? "#EAF3EE" : "#FFFFFF"
                                                border.width: 1
                                                border.color: optRow.selected ? Theme.accent : "#E0D3B4"

                                                RowLayout {
                                                    id: optBody
                                                    anchors.left: parent.left
                                                    anchors.right: parent.right
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    anchors.leftMargin: 10
                                                    anchors.rightMargin: 10
                                                    spacing: 8

                                                    Rectangle {
                                                        Layout.preferredWidth: 16
                                                        Layout.preferredHeight: 16
                                                        Layout.alignment: Qt.AlignTop
                                                        radius: qItem.qMulti ? 4 : 8
                                                        color: optRow.selected ? Theme.accent : "#FFFFFF"
                                                        border.width: 1.5
                                                        border.color: optRow.selected ? Theme.accent : "#B9C8C0"
                                                        Text {
                                                            visible: optRow.selected
                                                            anchors.centerIn: parent
                                                            text: "✓"
                                                            color: "#FFFFFF"
                                                            font.pixelSize: 10
                                                            font.weight: Font.Bold
                                                        }
                                                    }
                                                    ColumnLayout {
                                                        Layout.fillWidth: true
                                                        spacing: 2
                                                        RowLayout {
                                                            Layout.fillWidth: true
                                                            spacing: 6
                                                            Text {
                                                                Layout.fillWidth: true
                                                                text: modelData.label
                                                                color: Theme.ink
                                                                font.pixelSize: 13
                                                                font.weight: Font.DemiBold
                                                                wrapMode: Text.Wrap
                                                                textFormat: Text.PlainText
                                                            }
                                                            Rectangle {
                                                                visible: modelData.recommended === true
                                                                implicitWidth: recTxt.implicitWidth + 12
                                                                implicitHeight: 19
                                                                radius: 5
                                                                color: "#E7F1EA"
                                                                Text {
                                                                    id: recTxt
                                                                    anchors.centerIn: parent
                                                                    text: "推荐"
                                                                    color: Theme.accent
                                                                    font.pixelSize: 10
                                                                    font.weight: Font.DemiBold
                                                                }
                                                            }
                                                        }
                                                        Text {
                                                            Layout.fillWidth: true
                                                            visible: (modelData.description || "").length > 0
                                                            text: modelData.description || ""
                                                            color: Theme.inkSoft
                                                            font.pixelSize: 11
                                                            wrapMode: Text.Wrap
                                                            textFormat: Text.PlainText
                                                        }
                                                    }
                                                }
                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: root.toggleStageOption(qItem.qIndex, modelData.label, qItem.qMulti)
                                                }
                                            }
                                        }

                                        TextField {
                                            Layout.fillWidth: true
                                            placeholderText: qItem.qMulti ? "其他 / 补充（可多选后追加你的想法）" : "以上都不合适？写下你的想法（选了选项也可补充）"
                                            font.pixelSize: 12
                                            text: root.stageCustom[qItem.qIndex] || ""
                                            onTextEdited: root.setStageCustom(qItem.qIndex, text)
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            Text {
                                                Layout.fillWidth: true
                                                text: "已选 " + ((root.stageSelected[qItem.qIndex] || []).length) + " 项"
                                                      + (qItem.qMulti ? " · 可多选" : " · 单选，再点一次取消")
                                                      + (((root.stageCustom[qItem.qIndex] || "").length > 0) ? " · 已写补充" : "")
                                                color: Theme.inkFaint
                                                font.pixelSize: 11
                                                wrapMode: Text.Wrap
                                            }
                                            Text {
                                                text: "跳过这题"
                                                color: Theme.accent
                                                font.pixelSize: 12
                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: root.clearStageAnswer(qItem.qIndex)
                                                }
                                            }
                                        }
                                    }
                                }

                                PoseButton {
                                    text: "提交回答，让 AI 出标准与任务"
                                    variant: "primary"
                                    enabled: !Goals.reviewing
                                    onClicked: root.submitStageAnswers()
                                }
                            }
                        }

                        // v0.15 审查 P1：AI 返回 0 个问题时也要有提交入口（否则 flow 死路）。
                        PoseButton {
                            Layout.fillWidth: true
                            visible: Goals.stageFlowActive && !Goals.stageHasQuestions && Goals.selectedKind === 0
                            text: "无需补充提问，直接生成标准与任务"
                            variant: "primary"
                            enabled: !Goals.reviewing
                            onClicked: root.submitStageAnswers()
                        }

                        // v0.25：手动直接设/改时间节点（不必重走两轮 AI 提问；支持从日历选日期填入）。
                        Rectangle {
                            objectName: "timeNodeCard"
                            visible: Goals.selectedKind === 0
                            Layout.fillWidth: true
                            implicitHeight: timeNodeCol.implicitHeight + 24
                            radius: 12
                            color: "#FBF9F4"
                            border.width: 1
                            border.color: Theme.line

                            ColumnLayout {
                                id: timeNodeCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 12
                                spacing: 8

                                RowLayout {
                                    Layout.fillWidth: true
                                    Text {
                                        Layout.fillWidth: true
                                        text: "时间节点：" + Goals.selectedTimeNodeLabel
                                        color: Theme.ink
                                        font.pixelSize: 13
                                        font.weight: Font.Medium
                                        textFormat: Text.PlainText
                                    }
                                    PoseButton {
                                        objectName: "timeNodeEditButton"
                                        text: root.editingTimeNode ? "收起" : "修改时间"
                                        variant: "soft"
                                        enabled: !Goals.reviewing
                                        onClicked: {
                                            if (root.editingTimeNode)
                                                root.editingTimeNode = false
                                            else
                                                root.beginTimeNodeEdit()
                                        }
                                    }
                                }

                                ColumnLayout {
                                    visible: root.editingTimeNode
                                    Layout.fillWidth: true
                                    spacing: 8

                                    ComboBox {
                                        id: timeKindCombo
                                        objectName: "timeKindCombo"
                                        Layout.preferredWidth: 220
                                        Layout.preferredHeight: 34
                                        model: ["无固定日期", "检查点日期", "考试日期"]
                                        currentIndex: 0
                                        font.pixelSize: 13
                                        background: Rectangle {
                                            radius: 8
                                            color: "#FFFFFF"
                                            border.width: 1
                                            border.color: timeKindCombo.activeFocus ? Theme.accent : "#DDD7CA"
                                        }
                                        contentItem: Text {
                                            leftPadding: 10
                                            text: timeKindCombo.currentText
                                            color: Theme.ink
                                            font.pixelSize: 13
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                        indicator: Text {
                                            x: timeKindCombo.width - width - 10
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "▾"
                                            color: Theme.inkSoft
                                            font.pixelSize: 11
                                        }
                                        delegate: ItemDelegate {
                                            width: timeKindCombo.width
                                            height: 30
                                            contentItem: Text {
                                                text: modelData
                                                color: Theme.ink
                                                font.pixelSize: 13
                                                verticalAlignment: Text.AlignVCenter
                                            }
                                            background: Rectangle {
                                                color: timeKindCombo.highlightedIndex === index ? Theme.accentTint : "#FFFFFF"
                                            }
                                        }
                                        popup: Popup {
                                            y: timeKindCombo.height + 3
                                            width: timeKindCombo.width
                                            padding: 3
                                            topPadding: 3
                                            bottomPadding: 3
                                            leftPadding: 3
                                            rightPadding: 3
                                            implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
                                            contentItem: ListView {
                                                clip: true
                                                implicitHeight: contentHeight
                                                model: timeKindCombo.popup.visible ? timeKindCombo.delegateModel : null
                                                currentIndex: timeKindCombo.highlightedIndex
                                            }
                                            background: Rectangle {
                                                radius: 8
                                                color: "#FFFFFF"
                                                border.width: 1
                                                border.color: Theme.line
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        Rectangle {
                                            objectName: "timeDateBox"
                                            Layout.preferredWidth: 185
                                            Layout.preferredHeight: 36
                                            radius: 8
                                            color: "#FFFFFF"
                                            border.width: 1
                                            border.color: timeDateInput.activeFocus ? Theme.accent : "#DDD7CA"

                                            TextInput {
                                                id: timeDateInput
                                                objectName: "timeDateInput"
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.verticalCenter: parent.verticalCenter
                                                anchors.leftMargin: 10
                                                anchors.rightMargin: 8
                                                clip: true
                                                selectByMouse: true
                                                font.pixelSize: 13
                                                color: Theme.ink
                                                verticalAlignment: TextInput.AlignVCenter
                                            }
                                            Text {
                                                visible: timeDateInput.text.length === 0
                                                anchors.left: parent.left
                                                anchors.leftMargin: 10
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: "YYYY-MM-DD（今天或以后）"
                                                color: Theme.inkFaint
                                                font.pixelSize: 12
                                            }
                                        }
                                        ComboBox {
                                            id: timeCalCombo
                                            objectName: "timeCalCombo"
                                            visible: root.calendarChoices.length > 1
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: 36
                                            model: root.calendarChoices
                                            textRole: "label"
                                            currentIndex: 0
                                            font.pixelSize: 12
                                            displayText: "从日历选日期填入"
                                            onActivated: function (index) { root.applyCalendarChoice(index) }
                                            background: Rectangle {
                                                radius: 8
                                                color: "#FFFFFF"
                                                border.width: 1
                                                border.color: "#DDD7CA"
                                            }
                                            contentItem: Text {
                                                leftPadding: 10
                                                rightPadding: 24
                                                text: timeCalCombo.displayText
                                                color: Theme.inkSoft
                                                font.pixelSize: 12
                                                verticalAlignment: Text.AlignVCenter
                                                elide: Text.ElideRight
                                            }
                                            indicator: Text {
                                                x: timeCalCombo.width - width - 8
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: "▾"
                                                color: Theme.inkSoft
                                                font.pixelSize: 11
                                            }
                                            delegate: ItemDelegate {
                                                width: timeCalCombo.width
                                                height: 28
                                                contentItem: Text {
                                                    text: modelData.label || modelData
                                                    color: Theme.ink
                                                    font.pixelSize: 12
                                                    textFormat: Text.PlainText
                                                    verticalAlignment: Text.AlignVCenter
                                                    elide: Text.ElideRight
                                                }
                                                background: Rectangle {
                                                    color: timeCalCombo.highlightedIndex === index ? Theme.accentTint : "#FFFFFF"
                                                }
                                            }
                                            popup: Popup {
                                                y: timeCalCombo.height + 3
                                                width: Math.max(timeCalCombo.width, 260)
                                                padding: 3
                                                topPadding: 3
                                                bottomPadding: 3
                                                leftPadding: 3
                                                rightPadding: 3
                                                implicitHeight: Math.min(240, contentItem.implicitHeight + topPadding + bottomPadding)
                                                contentItem: ListView {
                                                    clip: true
                                                    implicitHeight: Math.min(240, contentHeight)
                                                    model: timeCalCombo.popup.visible ? timeCalCombo.delegateModel : null
                                                    currentIndex: timeCalCombo.highlightedIndex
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

                                    Text {
                                        visible: Goals.error.length > 0
                                        Layout.fillWidth: true
                                        text: Goals.error
                                        color: Theme.danger
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                        textFormat: Text.PlainText
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        PoseButton {
                                            objectName: "saveTimeNodeButton"
                                            text: "保存时间"
                                            variant: "primary"
                                            enabled: !Goals.reviewing
                                            onClicked: root.saveTimeNodeForm()
                                        }
                                        PoseButton {
                                            objectName: "cancelTimeNodeButton"
                                            text: "取消"
                                            variant: "soft"
                                            onClicked: root.editingTimeNode = false
                                        }
                                        Item { Layout.fillWidth: true }
                                        Text {
                                            text: "截止日第二天自动归档，当天不归档"
                                            color: Theme.inkFaint
                                            font.pixelSize: 11
                                        }
                                    }
                                }
                            }
                        }

                        // v0.15：阶段完成标准卡；v0.18：AI 起草 → 三个按钮「确认 / 自定义 / 跳过」；
                        // 跳过=空标准；确认后由用户直接点「标记本阶段已完成」（不强制标准、不要证据、不考知识点）。
                        Rectangle {
                            Layout.fillWidth: true
                            visible: Goals.selectedKind === 0 && Goals.stageHasCompletion && !Goals.stageFlowActive
                            implicitHeight: completionColumn.implicitHeight + 28
                            radius: 12
                            color: Theme.accentTint
                            border.width: 1
                            border.color: "#CFE0D8"

                            ColumnLayout {
                                id: completionColumn
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 12
                                spacing: 6

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Text {
                                        text: {
                                            if (Goals.stageCompletionSkipped)
                                                return "阶段完成标准（已跳过 · 空标准）"
                                            if (Goals.selectedCompleted)
                                                return "阶段完成标准"
                                            return Goals.stageCompletionConfirmed ? "阶段完成标准（已确认）" : "阶段完成标准（AI 起草，待确认）"
                                        }
                                        color: Theme.ink
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                    }
                                    Item { Layout.fillWidth: true }
                                    PoseButton {
                                        visible: !Goals.stageCompletionConfirmed && !root.editingCriteria
                                        objectName: "confirmCompletionButton"
                                        text: "确认"
                                        variant: "soft"
                                        enabled: !Goals.reviewing
                                        onClicked: Goals.confirmStageCompletion()
                                    }
                                    PoseButton {
                                        visible: !Goals.stageCompletionConfirmed && !root.editingCriteria
                                        text: "自定义"
                                        variant: "soft"
                                        enabled: !Goals.reviewing
                                        onClicked: root.beginEditCriteria()
                                    }
                                    PoseButton {
                                        visible: !Goals.stageCompletionConfirmed && !root.editingCriteria
                                        objectName: "skipCompletionButton"
                                        text: "跳过"
                                        variant: "text"
                                        enabled: !Goals.reviewing
                                        onClicked: Goals.skipStageCompletion()
                                    }
                                    PoseButton {
                                        visible: Goals.stageCompletionConfirmed && !root.editingCriteria && !Goals.selectedCompleted
                                        text: "修改标准"
                                        variant: "text"
                                        enabled: !Goals.reviewing
                                        onClicked: root.beginEditCriteria()
                                    }
                                }

                                Repeater {
                                    model: Goals.stageCompletion.criteria || []
                                    delegate: Text {
                                        Layout.fillWidth: true
                                        text: "· " + modelData
                                        color: Theme.ink
                                        font.pixelSize: 13
                                        wrapMode: Text.Wrap
                                        textFormat: Text.PlainText
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: (Goals.stageCompletion.criteria || []).length === 0
                                    text: "还没设完成标准，做没做完由你自己判断"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }

                                // 自定义标准编辑区（非破坏性：只改 criteria 文字；≤8 条、每条≤80 字；保存即确认）。
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    visible: root.editingCriteria
                                    spacing: 6
                                    Text {
                                        text: "每行写一条，最多 8 条、每条 80 字内，保存后生效"
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                        wrapMode: Text.Wrap
                                    }
                                    Rectangle {
                                        Layout.fillWidth: true
                                        implicitHeight: 150
                                        radius: 8
                                        color: "#FFFFFF"
                                        border.width: 1
                                        border.color: "#D8C79C"
                                        TextArea {
                                            anchors.fill: parent
                                            anchors.margins: 6
                                            text: root.criteriaDraft
                                            wrapMode: TextEdit.Wrap
                                            font.pixelSize: 13
                                            color: Theme.ink
                                            background: null
                                            onTextEdited: root.criteriaDraft = text
                                        }
                                    }
                                    RowLayout {
                                        spacing: 8
                                        PoseButton {
                                            text: "保存自定义标准"
                                            variant: "primary"
                                            enabled: !Goals.reviewing
                                            onClicked: {
                                                if (Goals.saveCustomCompletion(root.criteriaDraft))
                                                    root.editingCriteria = false
                                            }
                                        }
                                        PoseButton {
                                            text: "取消"
                                            variant: "text"
                                            onClicked: root.editingCriteria = false
                                        }
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: Goals.stageCompletion.timeKind === "exam"
                                          ? ("考试节点：" + (Goals.stageCompletion.timeDate || "日期待补充"))
                                          : (Goals.stageCompletion.timeKind === "checkpoint"
                                             ? ("检查点：" + (Goals.stageCompletion.timeDate || "日期待补充"))
                                             : "无固定时间节点（由你自己判断是否完成）")
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: Goals.stageDispatchStopped
                                    text: "考试日已过，不再安排新任务"
                                    color: "#8A6218"
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                                // v0.19：AI 的提问与我的回答（回看；改某一题 → 重新载入问题重新回答）。
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    visible: (Goals.stageAnsweredQA || []).length > 0
                                    spacing: 4
                                    Text {
                                        text: "AI 的提问与我的回答（点「改这题」可重新回答）"
                                        color: Theme.inkSoft
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                    }
                                    Repeater {
                                        model: Goals.stageAnsweredQA
                                        delegate: RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            Text {
                                                Layout.fillWidth: true
                                                text: (modelData.header ? "【" + modelData.header + "】" : "") + modelData.question + "\n→ " + modelData.answer
                                                color: Theme.inkSoft
                                                font.pixelSize: 12
                                                lineHeight: 1.3
                                                wrapMode: Text.Wrap
                                                textFormat: Text.PlainText
                                            }
                                            Text {
                                                text: "改这题"
                                                color: Theme.accent
                                                font.pixelSize: 12
                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: Goals.reopenStageAnswers()
                                                }
                                            }
                                        }
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Text {
                                        visible: Goals.selectedCompleted
                                        text: "✓ 本阶段已完成 · " + Goals.selectedCompletedLabel
                                        color: Theme.accent
                                        font.pixelSize: 13
                                        font.weight: Font.DemiBold
                                        textFormat: Text.PlainText
                                    }
                                    Item { Layout.fillWidth: true }
                                    PoseButton {
                                        visible: !Goals.selectedCompleted && !root.editingCriteria
                                        objectName: "markStageCompleteButton"
                                        text: "✓ 标记本阶段已完成"
                                        variant: "primary"
                                        enabled: !Goals.reviewing
                                        onClicked: Goals.completeStage()
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: !Goals.selectedCompleted
                                    text: "做没做完由你自己判断，不用考试也不用交凭证"
                                    color: Theme.inkFaint
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }
                            }
                        }

                        // v0.16：AI 提议把考试日标记到日历——只增不删，需用户同意。
                        Rectangle {
                            Layout.fillWidth: true
                            visible: (Goals.stageCalendarProposal.title || "") !== ""
                            implicitHeight: calendarColumn.implicitHeight + 24
                            radius: 12
                            color: "#F2F7F4"
                            border.width: 1
                            border.color: "#CFE0D8"

                            ColumnLayout {
                                id: calendarColumn
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 12
                                spacing: 6

                                Text {
                                    Layout.fillWidth: true
                                    text: Goals.stageCalendarProposal.alreadyMarked
                                          ? ("日历已标记：" + Goals.stageCalendarProposal.date + " · " + Goals.stageCalendarProposal.title)
                                          : ("AI 建议把考试日加进日历：" + Goals.stageCalendarProposal.date + " · " + Goals.stageCalendarProposal.title + "
要加进日历吗？")
                                    color: Theme.ink
                                    font.pixelSize: 13
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    PoseButton {
                                        visible: !Goals.stageCalendarProposal.alreadyMarked
                                        text: "同意，标记到日历"
                                        variant: "primary"
                                        enabled: !Goals.reviewing
                                        onClicked: Goals.markStageCalendar()
                                    }
                                    PoseButton {
                                        text: Goals.stageCalendarProposal.alreadyMarked ? "知道了" : "暂不标记"
                                        variant: "text"
                                        onClicked: Goals.dismissStageCalendar()
                                    }
                                }
                            }
                        }

                        // v0.21（B2）：改目标 → 小改差分卡（先过目确认，确认前不动任务）。
                        Rectangle {
                            Layout.fillWidth: true
                            visible: Goals.hasPendingDiff
                            implicitHeight: diffColumn.implicitHeight + 28
                            radius: 12
                            color: "#FBF6EA"
                            border.width: 1
                            border.color: "#E3CFA3"

                            ColumnLayout {
                                id: diffColumn
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 12
                                spacing: 6

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 10
                                    Text {
                                        text: "目标改过了：AI 对比了上次的任务"
                                        color: Theme.ink
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                    }
                                    Item { Layout.fillWidth: true }
                                    Text {
                                        text: "已选 " + root.diffSelectedIdx.length + " 条"
                                        color: "#7A5A16"
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                        Layout.alignment: Qt.AlignVCenter
                                    }
                                    PoseButton {
                                        text: "取消"
                                        variant: "text"
                                        enabled: !Goals.reviewing && !Today.settling
                                        onClicked: Goals.discardDiff()
                                    }
                                    PoseButton {
                                        objectName: "applyDiffButton"
                                        text: root.diffSelectedIdx.length > 0
                                              ? "应用所选（" + root.diffSelectedIdx.length + " 条）"
                                              : "应用所选"
                                        variant: "primary"
                                        enabled: !Goals.reviewing && !Today.settling && root.diffSelectedIdx.length > 0
                                        onClicked: root.applyDiff()
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: Goals.diffSummary + "\n勾上的才会改，没勾的不动\n改量或替换会改原来那条未完成的（已完成或找不到就新加一条）"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }

                                Repeater {
                                    model: Goals.diffItems
                                    delegate: Rectangle {
                                        id: diffRow
                                        property var d: modelData
                                        property bool selectable: d.selectable === true
                                        property bool picked: selectable && root.isDiffSelected(d.idx)
                                        Layout.fillWidth: true
                                        implicitHeight: diffRowCol.implicitHeight + 14
                                        radius: 9
                                        color: !selectable ? "#F4F1E8" : (picked ? "#FFFFFF" : "#FAF8F2")
                                        border.width: 1
                                        border.color: picked ? "#C9A85C" : Theme.line

                                        RowLayout {
                                            id: diffRowCol
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.verticalCenter: parent.verticalCenter
                                            anchors.leftMargin: 10
                                            anchors.rightMargin: 10
                                            spacing: 8

                                            Text {
                                                text: !diffRow.selectable ? "—" : (diffRow.picked ? "✓" : "○")
                                                color: diffRow.picked ? "#7A5A16" : Theme.inkFaint
                                                font.pixelSize: 14
                                                Layout.alignment: Qt.AlignVCenter
                                            }
                                            Rectangle {
                                                Layout.preferredWidth: 40
                                                Layout.preferredHeight: 22
                                                Layout.alignment: Qt.AlignVCenter
                                                radius: 11
                                                color: diffRow.d.kind === "add" ? "#E8F1FA"
                                                       : (diffRow.d.kind === "keep" ? "#EEECE5" : "#F5EAD6")
                                                Text {
                                                    anchors.centerIn: parent
                                                    text: diffRow.d.kindLabel || ""
                                                    color: diffRow.d.kind === "add" ? "#2B4659"
                                                           : (diffRow.d.kind === "keep" ? Theme.inkSoft : "#7A5A16")
                                                    font.pixelSize: 11
                                                    font.weight: Font.DemiBold
                                                }
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                text: diffRow.d.kind === "add"
                                                      ? ("新增：" + diffRow.d.newTitle)
                                                      : (diffRow.d.kind === "keep"
                                                         ? (diffRow.d.newTitle + "（保留，不改）")
                                                         : ("旧：" + diffRow.d.oldTitle + "  →  新：" + diffRow.d.newTitle))
                                                color: diffRow.d.kind === "keep" ? Theme.inkFaint : Theme.ink
                                                font.pixelSize: 13
                                                wrapMode: Text.Wrap
                                                textFormat: Text.PlainText
                                            }
                                        }
                                        MouseArea {
                                            anchors.fill: parent
                                            enabled: diffRow.selectable
                                            cursorShape: diffRow.selectable ? Qt.PointingHandCursor : Qt.ArrowCursor
                                            onClicked: root.toggleDiffIdx(diffRow.d.idx)
                                        }
                                    }
                                }
                            }
                        }

                        // v0.17：AI 过目给出任务建议后，先弹这个提示；用户同意「使用 AI 辅助制定任务」才显示建议卡。
                        // v0.30：AI 生成任务建议在界面收起（后端与同意门 JS 函数全部保留，不删），这块卡片不显示。
                        Rectangle {
                            Layout.fillWidth: true
                            visible: false
                            implicitHeight: assistPromptColumn.implicitHeight + 24
                            radius: 12
                            color: "#EEF6F2"
                            border.width: 1
                            border.color: Theme.accent

                            ColumnLayout {
                                id: assistPromptColumn
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 12
                                spacing: 8

                                Text {
                                    Layout.fillWidth: true
                                    text: "是否使用 AI 辅助制定任务？"
                                    color: Theme.ink
                                    font.pixelSize: 16
                                    font.weight: Font.DemiBold
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: "AI 已经读完这份目标，并给出 " + Goals.selectedSuggestedTasks.length
                                          + " 条任务建议，你挑哪条才加哪条"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    PoseButton {
                                        text: "使用 AI 辅助制定任务"
                                        variant: "primary"
                                        enabled: !Goals.reviewing
                                        onClicked: root.acceptAiTaskAssist()
                                    }
                                    PoseButton {
                                        text: "不用，我自己写"
                                        variant: "text"
                                        enabled: !Goals.reviewing
                                        onClicked: root.declineAiTaskAssist()
                                    }
                                }
                            }
                        }

                        // v0.30：AI 建议任务卡在界面收起（代码与 adoptSelectedSuggestions 等 JS 函数保留；差分确认卡不受影响）。
                        Rectangle {
                            Layout.fillWidth: true
                            visible: false
                            implicitHeight: suggestionColumn.implicitHeight + 28
                            radius: 12
                            color: Theme.accentTint
                            border.width: 1
                            border.color: "#CFE0D8"

                            ColumnLayout {
                                id: suggestionColumn
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                anchors.topMargin: 12
                                spacing: 6

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 10

                                    Text {
                                        text: "AI 为当前三日周期建议的任务"
                                        color: Theme.ink
                                        font.pixelSize: 15
                                        font.weight: Font.DemiBold
                                    }
                                    Text {
                                        visible: Today.settling
                                        text: "（日报生成中，暂不能采用）"
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                        Layout.alignment: Qt.AlignVCenter
                                    }
                                    Item { Layout.fillWidth: true }
                                    Text {
                                        text: "已选 " + root.selectedSuggestionIdx.length + " / " + Goals.selectedSuggestedTasks.length + " 条"
                                        color: Theme.accent
                                        font.pixelSize: 12
                                        font.weight: Font.DemiBold
                                        Layout.alignment: Qt.AlignVCenter
                                        textFormat: Text.PlainText
                                    }
                                    PoseButton {
                                        text: "忽略"
                                        variant: "text"
                                        enabled: !Goals.reviewing && !Today.settling
                                        onClicked: Goals.discardSuggestedTasks()
                                    }
                                    PoseButton {
                                        text: root.selectedSuggestionIdx.length > 0
                                              ? "采用所选（" + root.selectedSuggestionIdx.length + " 条），加入「任务」"
                                              : "采用所选，加入「任务」"
                                        variant: "primary"
                                        enabled: !Goals.reviewing && !Today.settling && root.selectedSuggestionIdx.length > 0
                                        objectName: "adoptSuggestedTasksButton"
                                        onClicked: root.adoptSelectedSuggestions()
                                    }
                                }

                                // 每条建议独立决定：勾上=使用，不勾=不使用；点整行切换。
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12
                                    Text {
                                        text: "点任务行切换「使用 / 不使用」；也可："
                                        color: Theme.inkFaint
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        text: "全选"
                                        color: Theme.accent
                                        font.pixelSize: 11
                                        font.weight: Font.DemiBold
                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: if (!Goals.reviewing && !Today.settling) root.resetSuggestionSelection()
                                        }
                                    }
                                    Text {
                                        text: "全不选"
                                        color: Theme.accent
                                        font.pixelSize: 11
                                        font.weight: Font.DemiBold
                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: if (!Goals.reviewing && !Today.settling) root.clearSuggestionSelection()
                                        }
                                    }
                                }

                                Repeater {
                                    model: Goals.selectedSuggestedTasks
                                    delegate: Rectangle {
                                        id: sugRow
                                        Layout.fillWidth: true
                                        implicitHeight: sugLine.implicitHeight + 10
                                        radius: 8
                                        color: sugMouse.containsMouse ? "#E2EEE8" : "#00FFFFFF"

                                        RowLayout {
                                            id: sugLine
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.verticalCenter: parent.verticalCenter
                                            anchors.leftMargin: 4
                                            anchors.rightMargin: 6
                                            spacing: 8

                                            Rectangle {
                                                Layout.preferredWidth: 18
                                                Layout.preferredHeight: 18
                                                radius: 5
                                                Layout.alignment: Qt.AlignTop
                                                color: root.isSuggestionSelected(index) ? Theme.accent : "#FFFFFF"
                                                border.width: 1.5
                                                border.color: root.isSuggestionSelected(index) ? Theme.accent : "#B9C8C0"
                                                Text {
                                                    visible: root.isSuggestionSelected(index)
                                                    anchors.centerIn: parent
                                                    text: "✓"
                                                    color: "#FFFFFF"
                                                    font.pixelSize: 11
                                                    font.weight: Font.Bold
                                                }
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                text: modelData
                                                color: root.isSuggestionSelected(index) ? Theme.ink : Theme.inkSoft
                                                font.pixelSize: 14
                                                wrapMode: Text.Wrap
                                                textFormat: Text.PlainText
                                            }
                                            Text {
                                                text: root.isSuggestionSelected(index) ? "使用" : "不使用"
                                                color: root.isSuggestionSelected(index) ? Theme.accent : Theme.inkFaint
                                                font.pixelSize: 12
                                                font.weight: root.isSuggestionSelected(index) ? Font.DemiBold : Font.Normal
                                                Layout.alignment: Qt.AlignTop
                                                Layout.rightMargin: 4
                                                textFormat: Text.PlainText
                                            }
                                        }
                                        MouseArea {
                                            id: sugMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: root.toggleSuggestionIdx(index)
                                        }
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    visible: Goals.selectedSuggestionHint.length > 0
                                    text: Goals.selectedSuggestionHint
                                    color: Theme.inkSoft
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: "只面向当前这个三日周期
已选 " + root.selectedSuggestionIdx.length + " 条会放进「任务」标「助手生成」，没选的不加
点「忽略」就一条都不加"
                                    color: Theme.inkSoft
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            Layout.topMargin: 2
                            text: "点「让 AI 过目」会把全文发给当前模型（如 DeepSeek），反馈只存在本机"
                            color: Theme.inkFaint
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                        }
                    }
                }
            }

            // ─────────────────────────── 新建 / 编辑 ───────────────────────────
            ColumnLayout {
                anchors.fill: parent
                visible: root.page === "edit"
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    PoseButton {
                        text: "← 取消"
                        variant: "text"
                        onClicked: root.cancelEdit()
                    }
                    Item { Layout.fillWidth: true }
                    PoseButton {
                        text: "导入文档…"
                        variant: "soft"
                        enabled: !Goals.reviewing
                        onClicked: {
                            root.fileMessage = ""
                            root.fileMessageIsError = false
                            importDialog.open()
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Text {
                        text: root.editId > 0 ? "编辑目标文档" : "新建目标文档"
                        color: Theme.ink
                        font.pixelSize: 20
                        font.weight: Font.DemiBold
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        text: contentInput.length + " / 20000 字"
                        color: contentInput.length > 20000 ? Theme.danger : Theme.inkFaint
                        font.pixelSize: 12
                        Layout.alignment: Qt.AlignVCenter
                    }
                }

                Text {
                    Layout.fillWidth: true
                    visible: root.fileMessage.length > 0
                    text: root.fileMessage
                    color: root.fileMessageIsError ? Theme.danger : Theme.accent
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }
                Text {
                    Layout.fillWidth: true
                    visible: Goals.error.length > 0
                    text: Goals.error
                    color: Theme.danger
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                }

                // v0.14：新建页不显示标题输入（标题由 AI 读完后生成）；编辑已有文档时显示，用户可以改。
                Rectangle {
                    Layout.fillWidth: true
                    visible: root.editId > 0
                    implicitHeight: 44
                    radius: 10
                    color: "#FFFFFF"
                    border.width: 1
                    border.color: titleInput.activeFocus ? Theme.accent : "#DDD7CA"

                    TextInput {
                        id: titleInput
                        objectName: "goalTitleInput"
                        // 只在编辑已有文档时出现；新建时不显示（由 AI 生成）。
                        enabled: root.editId > 0
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        verticalAlignment: TextInput.AlignVCenter
                        font.pixelSize: 16
                        color: Theme.ink
                        selectionColor: Theme.accentSoft
                        selectedTextColor: Theme.ink
                        selectByMouse: true
                        clip: true
                        maximumLength: 80
                        onTextEdited: root.draftTitle = text
                        onAccepted: contentInput.forceActiveFocus()
                    }
                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        verticalAlignment: Text.AlignVCenter
                        visible: titleInput.text.length === 0
                                 && titleInput.preeditText.length === 0
                                 && !titleInput.inputMethodComposing
                        text: "标题（可留空，自动取正文第一行）"
                        color: Theme.inkFaint
                        font.pixelSize: 15
                        elide: Text.ElideRight
                    }
                }

                // 目标类型选择框：两个选项「阶段目标」/「展望目标」（对应 kind 0 / 1）。
                // 尺寸按要求缩小到原并排卡片（各约 290×58）的约三分之一：高 28、宽约 132。
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Text {
                        text: "目标类型"
                        color: Theme.inkSoft
                        font.pixelSize: 12
                        Layout.alignment: Qt.AlignVCenter
                    }

                    ComboBox {
                        id: kindCombo
                        objectName: "goalKindCombo"
                        Layout.preferredWidth: 132
                        Layout.preferredHeight: 28
                        Layout.alignment: Qt.AlignVCenter
                        model: ["阶段目标"] // v0.30.1：「展望目标」仅在界面收起；后端 kind=1 逻辑与数据保留
                        currentIndex: 0
                        font.pixelSize: 12
                        onActivated: function (index) { root.draftKind = 0 }

                        background: Rectangle {
                            radius: 8
                            color: "#FFFFFF"
                            border.width: 1
                            border.color: kindCombo.activeFocus ? Theme.accent : "#DDD7CA"
                        }
                        contentItem: Text {
                            leftPadding: 9
                            rightPadding: 22
                            text: kindCombo.currentText
                            color: Theme.ink
                            font.pixelSize: 12
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        indicator: Text {
                            x: kindCombo.width - width - 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: "▾"
                            color: Theme.inkSoft
                            font.pixelSize: 11
                        }
                        delegate: ItemDelegate {
                            width: kindCombo.width
                            height: 28
                            contentItem: Text {
                                text: modelData
                                color: Theme.ink
                                font.pixelSize: 12
                                verticalAlignment: Text.AlignVCenter
                            }
                            background: Rectangle {
                                color: (kindCombo.highlightedIndex === index) ? Theme.accentTint : "#FFFFFF"
                            }
                        }
                        popup: Popup {
                            y: kindCombo.height + 3
                            width: kindCombo.width
                            // 必须显式设四个 padding：只设 padding 会被 Fluent 样式默认 top/bottomPadding 盖掉，
                            // 导致 contentItem 实际高度远小于内容（曾只显示 1 条、还自动滚到当前项）。
                            padding: 3
                            topPadding: 3
                            bottomPadding: 3
                            leftPadding: 3
                            rightPadding: 3
                            implicitHeight: contentItem.implicitHeight + topPadding + bottomPadding
                            contentItem: ListView {
                                clip: true
                                implicitHeight: contentHeight
                                model: kindCombo.popup.visible ? kindCombo.delegateModel : null
                                currentIndex: kindCombo.highlightedIndex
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

                    Text {
                        text: "一段时间内要达成的具体结果"
                        color: Theme.inkFaint
                        font.pixelSize: 11
                        Layout.alignment: Qt.AlignVCenter
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 120
                    radius: 12
                    color: "#FFFFFF"
                    border.width: 1
                    border.color: contentInput.activeFocus ? Theme.accent : "#DDD7CA"

                    ScrollView {
                        id: editorScroll
                        anchors.fill: parent
                        anchors.margins: 2
                        clip: true

                        TextArea {
                            id: contentInput
                            objectName: "goalContentInput"
                            width: editorScroll.availableWidth
                            placeholderText: "把目标写在这里：想达成什么，为什么重要，怎么算做到……\n保存后可以让 AI 起标题、写反馈\n也可以点上面「导入文档…」选 .txt / .md / .docx 文件"
                            // Fluent 样式默认 placeholder 颜色在浅色下几乎看不见；显式给一个浅灰，让新建页有引导。
                            placeholderTextColor: Theme.inkFaint
                            wrapMode: TextEdit.Wrap
                            font.pixelSize: 15
                            color: Theme.ink
                            selectionColor: Theme.accentSoft
                            selectedTextColor: Theme.ink
                            selectByMouse: true
                            persistentSelection: true
                            textFormat: TextEdit.PlainText
                            background: null
                            leftPadding: 12
                            rightPadding: 12
                            topPadding: 8
                            bottomPadding: 10
                            onTextEdited: root.draftContent = text
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Text {
                        Layout.fillWidth: true
                        text: root.editId === 0
                              ? "保存后就能在列表里看到，点「让 AI 生成标题并阅读」起标题写反馈"
                              : "保存后更新这份目标，你手动设的时间节点保留，AI 问答和标准重来"
                        color: Theme.inkFaint
                        font.pixelSize: 11
                        wrapMode: Text.Wrap
                    }
                    PoseButton {
                        text: "取消"
                        variant: "soft"
                        onClicked: root.cancelEdit()
                    }
                    PoseButton {
                        text: "保存文档"
                        variant: "primary"
                        enabled: !Goals.reviewing
                        onClicked: root.saveDraft()
                    }
                }
            }
        }
    }

    FileDialog {
        id: importDialog
        title: "导入目标文档"
        nameFilters: [
            "文本文档 (*.txt *.md *.markdown)",
            "Word 文档 (*.docx)",
            "所有文件 (*)"
        ]
        onAccepted: root.importFile(selectedFile)
    }
}
