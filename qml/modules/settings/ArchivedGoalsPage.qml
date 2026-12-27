import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import POSE
import POSE.App 1.0

// v0.22（A2）「设置 → 归档目标」：已归档阶段目标的只读列表 + 展开详情 + 取消归档 + 删除。
//  - 取消归档（两步确认）→ Goals.unarchiveGoal(id)：回「目标」列表；完成状态保留；改截止日前不再自动归档。
//  - 删除（两步确认）→ Goals.removeDocument(id)：删目标 + 它派生的自动记忆。
// QML 回归入口见 第二轮工程网 §4.1。
Item {
    id: root
    objectName: "archiveAdminPage"

    property int expandedId: 0
    property string armedAction: ""   // "" | "unarchive" | "delete"
    property int armedId: 0
    property string searchQuery: ""
    property string pageError: ""

    readonly property var filteredGoals: {
        const all = Goals.archivedGoals || []
        const q = root.searchQuery.trim().toLowerCase()
        const out = []
        for (var i = 0; i < all.length; ++i) {
            const g = all[i]
            if (q.length > 0) {
                const t = (g.title || "").toLowerCase()
                const c = (g.content || "").toLowerCase()
                if (t.indexOf(q) < 0 && c.indexOf(q) < 0) continue
            }
            out.push(g)
        }
        return out
    }
    readonly property int filteredCount: filteredGoals.length

    function toggleExpand(id) {
        root.cancelAction()
        root.expandedId = (root.expandedId === id) ? 0 : id
    }
    function setSearch(text) {
        root.cancelAction()
        searchInput.text = text || ""
        root.searchQuery = text || ""
    }
    function clearSearch() { root.setSearch("") }
    function cancelAction() {
        root.armedAction = ""
        root.armedId = 0
    }
    function armUnarchive(id) {
        root.armedAction = "unarchive"
        root.armedId = id
        root.pageError = ""
    }
    function armDelete(id) {
        root.armedAction = "delete"
        root.armedId = id
        root.pageError = ""
    }
    function confirmUnarchive(id) {
        if (root.armedAction !== "unarchive" || root.armedId !== id)
            return
        if (Goals.unarchiveGoal(id)) {
            root.cancelAction()
            if (root.expandedId === id)
                root.expandedId = 0
        } else {
            root.pageError = Goals.error
        }
    }
    function confirmDelete(id) {
        if (root.armedAction !== "delete" || root.armedId !== id)
            return
        if (Goals.removeDocument(id)) {
            root.cancelAction()
            if (root.expandedId === id)
                root.expandedId = 0
        } else {
            root.pageError = Goals.error
        }
    }
    function statusColor(g) { return g.completed === true ? Theme.accent : Theme.inkSoft }
    function modeColor(g) { return g.archiveMode === "auto" ? "#7A5A16" : "#2B4659" }

    Connections {
        target: Goals
        function onChanged() {
            // 列表变了：当前展开/待确认的对象若已不在归档列表里 → 清掉
            var found = false
            var all = Goals.archivedGoals || []
            for (var i = 0; i < all.length; ++i)
                if (all[i].id === root.armedId) { found = true; break }
            if (!found) root.cancelAction()
        }
    }

    Component.onCompleted: {
        Goals.refresh()
        if (typeof uiArchiveExpand !== "undefined" && uiArchiveExpand > 0)
            root.expandedId = uiArchiveExpand
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Text {
            text: "归档目标"
            color: Theme.ink
            font.pixelSize: 22
            font.weight: Font.DemiBold
        }
        Item { Layout.preferredHeight: 6 }
        Text {
            Layout.fillWidth: true
            text: "到期自动收进来和你手动归档的目标都在这里\n可以看原文，也可以放回目标列表或删掉"
            color: Theme.inkSoft
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
        Item { Layout.preferredHeight: 14 }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            Text {
                objectName: "archiveCountLabel"
                text: "共 " + (Goals.archivedGoals ? Goals.archivedGoals.length : 0) + " 个"
                color: Theme.accent
                font.pixelSize: 13
                font.weight: Font.DemiBold
            }
            Item { Layout.fillWidth: true }

            Rectangle {
                Layout.preferredWidth: 300
                implicitHeight: 36
                radius: 9
                color: "#FBF9F4"
                border.width: 1
                border.color: Theme.line

                TextInput {
                    id: searchInput
                    objectName: "archiveSearchInput"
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
                    text: "搜索标题或正文…"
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
                        onClicked: root.clearSearch()
                    }
                }
            }
        }
        Item { Layout.preferredHeight: 8 }

        Text {
            Layout.fillWidth: true
            visible: root.pageError.length > 0
            text: root.pageError
            color: Theme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
        Text {
            Layout.fillWidth: true
            visible: root.pageError.length === 0 && Goals.error.length > 0
            text: Goals.error
            color: Theme.danger
            font.pixelSize: 12
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
        Text {
            Layout.fillWidth: true
            visible: root.pageError.length === 0 && Goals.error.length === 0 && Goals.notice.length > 0
            text: Goals.notice
            color: Theme.accent
            font.pixelSize: 12
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
        Item { Layout.preferredHeight: 6 }

        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: listCol.implicitHeight + 12
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            ColumnLayout {
                id: listCol
                width: flick.width - 12
                spacing: 10

                Text {
                    Layout.fillWidth: true
                    visible: (Goals.archivedGoals ? Goals.archivedGoals.length : 0) === 0
                    text: "还没有归档的目标，过了截止日或手动归档后会出现在这里"
                    color: Theme.inkFaint
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    topPadding: 18
                }
                Text {
                    Layout.fillWidth: true
                    visible: (Goals.archivedGoals ? Goals.archivedGoals.length : 0) > 0 && root.filteredCount === 0
                    text: "没找到匹配的归档目标"
                    color: Theme.inkFaint
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    topPadding: 18
                }

                Repeater {
                    model: root.filteredGoals
                    delegate: Rectangle {
                        id: gCard
                        property var g: modelData
                        property bool expanded: root.expandedId === g.id
                        property bool armedU: root.armedAction === "unarchive" && root.armedId === g.id
                        property bool armedD: root.armedAction === "delete" && root.armedId === g.id
                        Layout.fillWidth: true
                        implicitHeight: gBody.implicitHeight + 22
                        radius: 12
                        color: expanded ? "#FBF9F4" : Theme.surface
                        border.width: 1
                        border.color: expanded ? "#CFE0D8" : "#E7E1D5"

                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.toggleExpand(gCard.g.id)
                        }

                        ColumnLayout {
                            id: gBody
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.leftMargin: 14
                            anchors.rightMargin: 14
                            anchors.topMargin: 11
                            spacing: 6

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Text {
                                    text: gCard.expanded ? "▾" : "▸"
                                    color: Theme.accent
                                    font.pixelSize: 14
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: gCard.g.title
                                    color: Theme.ink
                                    font.pixelSize: 15
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                    textFormat: Text.PlainText
                                }
                                Rectangle {
                                    Layout.preferredWidth: stLabel.implicitWidth + 16
                                    Layout.preferredHeight: 22
                                    radius: 11
                                    color: gCard.g.completed === true ? Theme.accentSoft : "#F1EFE9"
                                    Text {
                                        id: stLabel
                                        anchors.centerIn: parent
                                        text: gCard.g.statusLabel || ""
                                        color: root.statusColor(gCard.g)
                                        font.pixelSize: 11
                                        font.weight: Font.DemiBold
                                    }
                                }
                                Rectangle {
                                    Layout.preferredWidth: mdLabel.implicitWidth + 16
                                    Layout.preferredHeight: 22
                                    radius: 11
                                    color: gCard.g.archiveMode === "auto" ? "#FBF2DF" : "#EEF3F9"
                                    Text {
                                        id: mdLabel
                                        anchors.centerIn: parent
                                        text: gCard.g.archiveModeLabel || ""
                                        color: root.modeColor(gCard.g)
                                        font.pixelSize: 11
                                        font.weight: Font.DemiBold
                                    }
                                }
                                Text {
                                    text: gCard.g.archivedLabel || ""
                                    color: Theme.inkFaint
                                    font.pixelSize: 12
                                    Layout.alignment: Qt.AlignVCenter
                                }
                            }

                            // 展开详情
                            ColumnLayout {
                                Layout.fillWidth: true
                                visible: gCard.expanded
                                spacing: 8
                                Layout.topMargin: 4

                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: bodyText.implicitHeight + 20
                                    radius: 9
                                    color: Theme.surface
                                    border.width: 1
                                    border.color: Theme.lineSoft
                                    Text {
                                        id: bodyText
                                        x: 10
                                        y: 10
                                        width: parent.width - 20
                                        text: gCard.g.content || ""
                                        color: Theme.ink
                                        font.pixelSize: 13
                                        lineHeight: 1.45
                                        wrapMode: Text.Wrap
                                        textFormat: Text.PlainText
                                    }
                                }

                                Text {
                                    text: "完成标准"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: (gCard.g.criteriaText || "").length > 0 ? gCard.g.criteriaText : "没有完成标准"
                                    color: (gCard.g.criteriaText || "").length > 0 ? Theme.ink : Theme.inkFaint
                                    font.pixelSize: 13
                                    lineHeight: 1.4
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }

                                Text {
                                    text: "AI 的提问与我的回答"
                                    color: Theme.inkSoft
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: (gCard.g.qaText || "").length > 0 ? gCard.g.qaText : "没有问答记录"
                                    color: (gCard.g.qaText || "").length > 0 ? Theme.ink : Theme.inkFaint
                                    font.pixelSize: 13
                                    lineHeight: 1.4
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: "完成时间：" + ((gCard.g.completedLabel || "").length > 0 ? gCard.g.completedLabel : "—")
                                          + "　｜　截止日：" + ((gCard.g.deadlineLabel || "").length > 0 ? gCard.g.deadlineLabel : "—")
                                          + "　｜　归档：" + (gCard.g.archivedLabel || "") + " · " + (gCard.g.archiveModeLabel || "")
                                    color: Theme.inkFaint
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Item { Layout.fillWidth: true }
                                    PoseButton {
                                        visible: gCard.armedU || gCard.armedD
                                        text: "取消"
                                        variant: "text"
                                        onClicked: root.cancelAction()
                                    }
                                    PoseButton {
                                        objectName: "archiveUnarchiveButton"
                                        visible: !gCard.armedU && !gCard.armedD
                                        text: "取消归档"
                                        variant: "soft"
                                        onClicked: root.armUnarchive(gCard.g.id)
                                    }
                                    PoseButton {
                                        objectName: "archiveConfirmUnarchiveButton"
                                        visible: gCard.armedU
                                        text: "确认取消归档"
                                        variant: "primary"
                                        onClicked: root.confirmUnarchive(gCard.g.id)
                                    }
                                    PoseButton {
                                        objectName: "archiveDeleteButton"
                                        visible: !gCard.armedU && !gCard.armedD
                                        text: "删除"
                                        variant: "text"
                                        foreground: Theme.danger
                                        onClicked: root.armDelete(gCard.g.id)
                                    }
                                    PoseButton {
                                        objectName: "archiveConfirmDeleteButton"
                                        visible: gCard.armedD
                                        text: "确认删除"
                                        variant: "soft"
                                        foreground: Theme.danger
                                        onClicked: root.confirmDelete(gCard.g.id)
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: gCard.armedU || gCard.armedD
                                    text: gCard.armedU
                                          ? "放回后回到「目标」列表，改日期前不会再自动归档"
                                          : "删掉后找不回来，相关的自动记录也会一起清掉"
                                    color: gCard.armedU ? Theme.accent : Theme.danger
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
