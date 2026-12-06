import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    required property var plannerStyle
    property var importController

    component PlannerButton: PlannerControls.PlannerButton { plannerStyle: root.plannerStyle }
    component PlannerField: PlannerControls.PlannerField { plannerStyle: root.plannerStyle }
    component PlannerComboBox: PlannerControls.PlannerComboBox { plannerStyle: root.plannerStyle }
    component PlannerCheckBox: PlannerControls.PlannerCheckBox { plannerStyle: root.plannerStyle }
    component PlannerDialog: PlannerControls.PlannerDialog { plannerStyle: root.plannerStyle }
    component PlannerProgressBar: PlannerControls.PlannerProgressBar { plannerStyle: root.plannerStyle }

    function open() {
        if (root.importController) root.importController.openDialog()
        importDialog.open()
    }

    PlannerDialog {
        id: importDialog
        modal: true
        title: qsTranslate("PlannerPanel", "Import tasks from SomethingQt")
        preferredWidth: 980; preferredHeight: 760
        standardButtons: Dialog.Close
        onClosed: if (root.importController) root.importController.closeDialog()
        contentItem: ColumnLayout {
            spacing: 9
            RowLayout {
                Layout.fillWidth: true; spacing: 7
                PlannerField {
                    id: sourceProfilePath
                    Layout.fillWidth: true
                    enabled: root.importController && !root.importController.importing
                    text: root.importController ? root.importController.profilePath : ""
                    placeholderText: qsTranslate("PlannerPanel", "Choose a SomethingQt SQLite profile")
                    selectByMouse: true
                    onEditingFinished: if (root.importController) root.importController.setProfilePath(text)
                    color: root.plannerStyle.text; placeholderTextColor: root.plannerStyle.muted
                    background: Rectangle { radius: 0; color: root.plannerStyle.surface; border.color: sourceProfilePath.activeFocus ? root.plannerStyle.info : root.plannerStyle.borderStrong }
                }
                PlannerButton { text: qsTranslate("PlannerPanel", "Browse…"); enabled: root.importController !== null && !root.importController.importing; onClicked: root.importController.browseProfile() }
                PlannerButton { text: root.importController && root.importController.loading ? qsTranslate("PlannerPanel", "Checking…") : qsTranslate("PlannerPanel", "Verify"); enabled: root.importController !== null && !root.importController.loading && !root.importController.importing; onClicked: { root.importController.setProfilePath(sourceProfilePath.text); root.importController.verifyConnection() } }
            }
            Text {
                font.family: root.plannerStyle.fontFamily
                Layout.fillWidth: true
                text: root.importController ? root.importController.connectionStatus : qsTranslate("PlannerPanel", "Import service is unavailable")
                color: root.importController && root.importController.verified ? root.plannerStyle.success : root.plannerStyle.muted
                font.pixelSize: 10; wrapMode: Text.WordWrap
            }
            Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
            RowLayout {
                Layout.fillWidth: true; spacing: 7
                PlannerField {
                    id: sourceSearch
                    Layout.fillWidth: true
                    text: root.importController ? root.importController.searchText : ""
                    placeholderText: qsTranslate("PlannerPanel", "Search titles")
                    onTextChanged: if (root.importController) root.importController.setSearchText(text)
                    color: root.plannerStyle.text; placeholderTextColor: root.plannerStyle.muted
                    background: Rectangle { radius: 0; color: root.plannerStyle.surface; border.color: sourceSearch.activeFocus ? root.plannerStyle.info : root.plannerStyle.borderStrong }
                }
                PlannerComboBox {
                    id: sourceTagFilter
                    Layout.preferredWidth: 150
                    model: (root.importController ? [qsTranslate("PlannerPanel", "All tags")].concat(root.importController.sourceTags) : [qsTranslate("PlannerPanel", "All tags")])
                    currentIndex: root.importController && root.importController.tagFilter.length > 0 ? Math.max(0, model.indexOf(root.importController.tagFilter)) : 0
                    onActivated: if (root.importController) root.importController.setTagFilter(index === 0 ? "" : currentText)
                }
                PlannerComboBox {
                    Layout.preferredWidth: 120
                    model: [qsTranslate("PlannerPanel", "Any priority"), qsTranslate("PlannerPanel", "High"), qsTranslate("PlannerPanel", "Medium"), qsTranslate("PlannerPanel", "Low")]
                    currentIndex: root.importController ? Math.max(0, ["", "high", "medium", "low"].indexOf(root.importController.priorityFilter)) : 0
                    onActivated: if (root.importController) root.importController.setPriorityFilter(["", "high", "medium", "low"][index])
                }
                PlannerComboBox {
                    Layout.preferredWidth: 125
                    model: [qsTranslate("PlannerPanel", "Any completion"), qsTranslate("PlannerPanel", "Incomplete"), qsTranslate("PlannerPanel", "Complete")]
                    currentIndex: root.importController ? root.importController.completionFilter + 1 : 0
                    onActivated: if (root.importController) root.importController.setCompletionFilter(index === 0 ? -1 : index === 1 ? 0 : 1)
                }
            }
            RowLayout {
                Layout.fillWidth: true; spacing: 8
                Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Import:"); color: root.plannerStyle.secondary; font.pixelSize: 10 }
                PlannerComboBox {
                    id: importMode
                    Layout.preferredWidth: 205
                    textRole: "text"; valueRole: "value"
                    model: [
                        { text: qsTranslate("PlannerPanel", "Selected tasks"), value: "selected" },
                        { text: qsTranslate("PlannerPanel", "Tasks matching tags"), value: "tags" },
                        { text: qsTranslate("PlannerPanel", "All compatible tasks"), value: "all" }
                    ]
                }
                Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Destination Workspace:"); color: root.plannerStyle.secondary; font.pixelSize: 10 }
                PlannerComboBox {
                    id: destinationWorkspace
                    Layout.fillWidth: true
                    model: root.importController ? root.importController.workspaceOptions : []
                    textRole: "name"; valueRole: "id"
                    currentIndex: {
                        if (!root.importController) return -1
                        for (var wi = 0; wi < model.length; ++wi)
                            if (model[wi].id === root.importController.destinationWorkspaceId) return wi
                        return -1
                    }
                    onActivated: if (root.importController) root.importController.setDestinationWorkspaceId(currentValue)
                    Component.onCompleted: {
                        if (!root.importController) return
                        for (var i = 0; i < root.importController.workspaceOptions.length; ++i)
                            if (root.importController.workspaceOptions[i].id === root.importController.destinationWorkspaceId) { currentIndex = i; break }
                    }
                }
            }
            Rectangle {
                visible: importMode.currentValue === "tags"
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                radius: 0; color: root.plannerStyle.surface; border.color: root.plannerStyle.border
                ScrollView {
                    anchors.fill: parent; anchors.margins: 4; clip: true
                    Flow {
                        width: parent.width
                        spacing: 4
                        Repeater {
                            model: root.importController ? root.importController.sourceTags : []
                            delegate: PlannerCheckBox {
                                required property string modelData
                                text: modelData
                                checked: root.importController ? root.importController.isImportTagSelected(modelData) : false
                                onToggled: if (root.importController) root.importController.toggleImportTag(modelData, checked)
                            }
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true; spacing: 7
                Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "%1 source tasks · %2 selected").arg(root.importController ? root.importController.totalCount : 0).arg(root.importController ? root.importController.selectedCount : 0); color: root.plannerStyle.secondary; font.pixelSize: 10; Layout.fillWidth: true }
                PlannerButton { text: qsTranslate("PlannerPanel", "Select all visible"); enabled: root.importController && root.importController.tasks.length > 0; onClicked: root.importController.selectAllVisible() }
                PlannerButton { text: qsTranslate("PlannerPanel", "Clear selection"); enabled: root.importController && root.importController.selectedCount > 0; onClicked: root.importController.clearSelection() }
            }
            Rectangle {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 180
                radius: 0; color: root.plannerStyle.surface; border.color: root.plannerStyle.border
                ListView {
                    id: sourceTaskList
                    anchors.fill: parent; anchors.margins: 4; clip: true; spacing: 3
                    model: root.importController ? root.importController.tasks : []
                    delegate: Rectangle {
                        required property var modelData
                        width: sourceTaskList.width; height: 54; radius: 0
                        color: modelData.selected ? root.plannerStyle.activeSurface : "transparent"
                        RowLayout {
                            anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 6; spacing: 7
                            PlannerCheckBox {
                                checked: modelData.selected
                                onToggled: if (root.importController) root.importController.selectTask(modelData.sourceTaskId, checked)
                            }
                            ColumnLayout {
                                Layout.fillWidth: true; spacing: 2
                                Text { font.family: root.plannerStyle.fontFamily; text: modelData.title; color: root.plannerStyle.text; font.pixelSize: 11; elide: Text.ElideRight; Layout.fillWidth: true }
                                Text {
                                    font.family: root.plannerStyle.fontFamily
                                    text: qsTranslate("PlannerPanel", "#%1 · %2 · %3 priority · %4").arg(modelData.sourceTaskId).arg(modelData.completed ? qsTranslate("PlannerPanel", "Complete") : qsTranslate("PlannerPanel", "Incomplete")).arg(modelData.priority).arg((modelData.tags || []).join(", ") || qsTranslate("PlannerPanel", "no tags"))
                                    color: root.plannerStyle.muted; font.pixelSize: 9; elide: Text.ElideRight; Layout.fillWidth: true
                                }
                            }
                            Text { font.family: root.plannerStyle.fontFamily; visible: modelData.importCount > 0; text: qsTranslate("PlannerPanel", "Imported ×%1").arg(modelData.importCount); color: root.plannerStyle.warning; font.pixelSize: 9 }
                            PlannerButton { compact: true; text: qsTranslate("PlannerPanel", "Preview"); onClicked: if (root.importController) { root.importController.previewTask(modelData.sourceTaskId); sourcePreviewDialog.open() } }
                        }
                    }
                    Text { font.family: root.plannerStyle.fontFamily; anchors.centerIn: parent; visible: sourceTaskList.count === 0 && root.importController && root.importController.verified && !root.importController.loading; text: qsTranslate("PlannerPanel", "No tasks match these filters."); color: root.plannerStyle.muted; font.pixelSize: 11 }
                    BusyIndicator { anchors.centerIn: parent; running: root.importController ? root.importController.loading : false; visible: running }
                }
            }
            RowLayout {
                Layout.fillWidth: true; spacing: 8
                PlannerButton { text: qsTranslate("PlannerPanel", "Previous"); enabled: root.importController && root.importController.page > 0 && !root.importController.loading; onClicked: root.importController.previousPage() }
                Text { font.family: root.plannerStyle.fontFamily; text: root.importController ? qsTranslate("PlannerPanel", "Page %1 · %2 tasks").arg(root.importController.page + 1).arg(root.importController.totalCount) : ""; color: root.plannerStyle.muted; font.pixelSize: 9; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter }
                PlannerButton { text: qsTranslate("PlannerPanel", "Next"); enabled: root.importController && (root.importController.page + 1) * root.importController.pageSize < root.importController.totalCount && !root.importController.loading; onClicked: root.importController.nextPage() }
                PlannerButton {
                    text: root.importController && root.importController.loading && !root.importController.importing ? qsTranslate("PlannerPanel", "Preparing…") : qsTranslate("PlannerPanel", "Review import…")
                    enabled: root.importController && root.importController.verified && !root.importController.loading && !root.importController.importing && root.importController.destinationWorkspaceId.length > 0
                    onClicked: root.importController.prepareImport(importMode.currentValue)
                    background: Rectangle { radius: 0; color: parent.enabled ? root.plannerStyle.accent : root.plannerStyle.activeSurface }
                    contentItem: Text { font.family: root.plannerStyle.fontFamily; text: parent.text; color: parent.enabled ? "white" : root.plannerStyle.muted; font.pixelSize: 10; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; leftPadding: 10; rightPadding: 10 }
                }
            }
            PlannerProgressBar { Layout.fillWidth: true; visible: root.importController && root.importController.importing; from: 0; to: 100; value: root.importController ? root.importController.progress : 0 }
            RowLayout {
                Layout.fillWidth: true
                Text { font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true; visible: root.importController && root.importController.importing; text: root.importController ? root.importController.progressMessage : ""; color: root.plannerStyle.secondary; font.pixelSize: 9; wrapMode: Text.WordWrap }
                PlannerButton { visible: root.importController && root.importController.importing; text: qsTranslate("PlannerPanel", "Cancel import"); onClicked: root.importController.cancelImport() }
            }
            Text { font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true; visible: root.importController && root.importController.error.length > 0; text: root.importController ? root.importController.error : ""; color: root.plannerStyle.error; font.pixelSize: 10; wrapMode: Text.WordWrap }
            Text { font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true; visible: root.importController && root.importController.resultMessage.length > 0; text: root.importController ? root.importController.resultMessage : ""; color: root.plannerStyle.success; font.pixelSize: 10; wrapMode: Text.WordWrap }
        }
    }

    PlannerDialog {
        id: sourcePreviewDialog
        modal: true; title: qsTranslate("PlannerPanel", "SomethingQt task preview")
        preferredWidth: 700; preferredHeight: 650
        standardButtons: Dialog.Close
        contentItem: ScrollView {
            id: previewScroll
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                width: previewScroll.availableWidth; spacing: 8
                Text { font.family: root.plannerStyle.fontFamily; text: root.importController && root.importController.preview.title ? root.importController.preview.title : qsTranslate("PlannerPanel", "Loading task…"); color: root.plannerStyle.text; font.pixelSize: 17; font.weight: Font.DemiBold; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                Text { font.family: root.plannerStyle.fontFamily; text: root.importController ? qsTranslate("PlannerPanel", "Source ID %1 · revision %2 · %3 · %4 priority · %5 difficulty · deadline %6").arg(root.importController.preview.sourceTaskId || "—").arg(root.importController.preview.revision || "—").arg(root.importController.preview.completed ? qsTranslate("PlannerPanel", "Complete") : qsTranslate("PlannerPanel", "Incomplete")).arg(root.importController.preview.priority || "—").arg(root.importController.preview.difficulty || qsTranslate("PlannerPanel", "not set")).arg(root.importController.preview.dueDate || qsTranslate("PlannerPanel", "none")) : ""; color: root.plannerStyle.secondary; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Description"); color: root.plannerStyle.secondary; font.pixelSize: 10; font.weight: Font.DemiBold }
                Text { font.family: root.plannerStyle.fontFamily; text: root.importController && root.importController.preview.description !== undefined ? root.importController.preview.description : ""; color: root.plannerStyle.text; font.pixelSize: 10; wrapMode: Text.Wrap; textFormat: Text.PlainText; Layout.fillWidth: true }
                Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Tags: %1").arg(root.importController ? (root.importController.preview.tags || []).join(", ") || qsTranslate("PlannerPanel", "none") : ""); color: root.plannerStyle.secondary; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Original timestamps: created %1 · updated %2").arg(root.importController ? root.importController.preview.createdAt || "—" : "—").arg(root.importController ? root.importController.preview.updatedAt || "—" : "—"); color: root.plannerStyle.muted; font.pixelSize: 9; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Subtasks (%1)").arg(root.importController ? (root.importController.preview.subtasks || []).length : 0); color: root.plannerStyle.secondary; font.pixelSize: 10; font.weight: Font.DemiBold }
                Repeater {
                    model: root.importController ? (root.importController.preview.subtasks || []) : []
                    delegate: Text {
                        font.family: root.plannerStyle.fontFamily
                        required property var modelData
                        text: qsTranslate("PlannerPanel", "%1. %2 %3 · source ID %4").arg(modelData.position).arg(modelData.completed ? "✓" : "○").arg(modelData.title).arg(modelData.sourceId)
                        color: root.plannerStyle.text; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true
                    }
                }
            }
        }
    }

    PlannerDialog {
        id: importConfirmationDialog
        modal: true; title: qsTranslate("PlannerPanel", "Confirm task import")
        preferredWidth: 460
        standardButtons: Dialog.Cancel | Dialog.Ok
        onOpened: additionalCopies.checked = false
        contentItem: ColumnLayout {
            spacing: 9
            Text {
                font.family: root.plannerStyle.fontFamily
                Layout.fillWidth: true
                text: root.importController ? qsTranslate("PlannerPanel", "Import up to %1 tasks into %2?").arg(root.importController.expectedCount).arg(root.importController.destinationWorkspaceName) : ""
                color: root.plannerStyle.text; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
            Text { font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true; text: qsTranslate("PlannerPanel", "Existing source tasks are skipped by default. Imported tasks become independent DevHub copies; later changes or deletion in SomethingQt will not synchronize."); color: root.plannerStyle.secondary; font.pixelSize: 10; wrapMode: Text.WordWrap }
            PlannerCheckBox { id: additionalCopies; text: qsTranslate("PlannerPanel", "Import another independent copy of tasks already imported here"); checked: false }
        }
        onAccepted: if (root.importController) root.importController.startImport(additionalCopies.checked)
    }

    Connections {
        target: root.importController
        ignoreUnknownSignals: true
        function onConfirmationReady(expectedCount) { importConfirmationDialog.open() }
    }
}
