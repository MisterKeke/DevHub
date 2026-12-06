import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    required property var plannerStyle
    required property var plannerController
    property string selectedMilestoneId: ""
    readonly property bool opened: milestoneManager.visible || milestoneEditor.visible

    component PlannerButton: PlannerControls.PlannerButton { plannerStyle: root.plannerStyle }
    component PlannerCheckBox: PlannerControls.PlannerCheckBox { plannerStyle: root.plannerStyle }
    component PlannerDialog: PlannerControls.PlannerDialog { plannerStyle: root.plannerStyle }
    component PlannerField: PlannerControls.PlannerField { plannerStyle: root.plannerStyle }
    component PlannerProgressBar: PlannerControls.PlannerProgressBar { plannerStyle: root.plannerStyle }
    component PlannerTextArea: PlannerControls.PlannerTextArea { plannerStyle: root.plannerStyle }

    function openMilestoneEditor(id) {
        selectedMilestoneId = id || ""
        var item = null
        for (var i = 0; i < plannerController.milestones.length; ++i)
            if (plannerController.milestones[i].id === selectedMilestoneId) item = plannerController.milestones[i]
        milestoneTitleField.text = item ? item.title : ""
        milestoneDescriptionField.text = item ? item.description : ""
        milestoneStartField.text = item ? item.startDate : ""
        milestoneDueField.text = item ? item.dueDate : ""
        milestoneCompletedField.checked = item ? item.completed : false
        milestoneMessage.text = ""
        milestoneEditor.open()
    }
    function saveMilestoneEditor() {
        var values = { id: selectedMilestoneId, title: milestoneTitleField.text,
            description: milestoneDescriptionField.text, startDate: milestoneStartField.text.trim(),
            dueDate: milestoneDueField.text.trim(), completed: milestoneCompletedField.checked }
        if (plannerController.saveMilestone(values)) { milestoneEditor.close(); milestoneManager.open() }
        else milestoneMessage.text = plannerController.error || qsTranslate("PlannerPanel", "Review the milestone details and try again.")
    }
    function removeSelectedMilestone() {
        if (plannerController.removeMilestone(selectedMilestoneId)) {
            selectedMilestoneId = ""
            removeMilestoneDialog.close()
        }
    }

    function open() { milestoneManager.open() }
    function close() {
        milestoneManager.close()
        milestoneEditor.close()
        removeMilestoneDialog.close()
    }

    PlannerDialog {
        id: milestoneManager; modal: true; title: qsTranslate("PlannerPanel", "Workspace milestones"); standardButtons: Dialog.Close
        objectName: "plannerMilestoneManager"
        preferredWidth: 680; preferredHeight: 620
        contentItem: ColumnLayout {
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Milestone progress is calculated from tasks assigned in this workspace."); color: root.plannerStyle.muted; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                PlannerButton { text: qsTranslate("PlannerPanel", "＋ New milestone"); onClicked: { milestoneManager.close(); root.openMilestoneEditor("") } }
            }
            ListView {
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 6
                model: plannerController.milestones
                delegate: Rectangle {
                    required property var modelData
                    width: ListView.view.width; implicitHeight: milestoneRow.implicitHeight + 16
                    radius: 0; color: root.plannerStyle.surface; border.color: root.plannerStyle.border
                    ColumnLayout {
                        id: milestoneRow; anchors.fill: parent; anchors.margins: 8; spacing: 5
                        RowLayout {
                            Layout.fillWidth: true
                            Text { font.family: root.plannerStyle.fontFamily; text: modelData.title; color: root.plannerStyle.text; font.pixelSize: 11; font.weight: Font.DemiBold; Layout.fillWidth: true; elide: Text.ElideRight }
                            Text { font.family: root.plannerStyle.fontFamily; text: modelData.completed ? qsTranslate("PlannerPanel", "Complete") : qsTranslate("PlannerPanel", "Active"); color: modelData.completed ? root.plannerStyle.success : root.plannerStyle.muted; font.pixelSize: 9 }
                            PlannerButton { compact: true; text: "✎"; Accessible.name: qsTranslate("PlannerPanel", "Edit milestone"); onClicked: { milestoneManager.close(); root.openMilestoneEditor(modelData.id) } }
                            PlannerButton { compact: true; text: "×"; Accessible.name: qsTranslate("PlannerPanel", "Delete milestone"); onClicked: { root.selectedMilestoneId = modelData.id; removeMilestoneDialog.open() } }
                        }
                        Text { font.family: root.plannerStyle.fontFamily; visible: !!modelData.description; text: modelData.description; color: root.plannerStyle.secondary; font.pixelSize: 9; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                        RowLayout {
                            Layout.fillWidth: true
                            PlannerProgressBar { Layout.fillWidth: true; from: 0; to: 100; value: modelData.progress }
                            Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "%1% · %2/%3 tasks").arg(modelData.progress).arg(modelData.completedTaskCount).arg(modelData.taskCount); color: root.plannerStyle.secondary; font.pixelSize: 9 }
                            Text { font.family: root.plannerStyle.fontFamily; text: modelData.dueDate ? qsTranslate("PlannerPanel", "Due %1").arg(modelData.dueDate) : qsTranslate("PlannerPanel", "No due date"); color: root.plannerStyle.muted; font.pixelSize: 9 }
                        }
                        PlannerButton { text: qsTranslate("PlannerPanel", "View tasks"); onClicked: { plannerController.setMilestoneFilter(modelData.id); milestoneManager.close() } }
                    }
                }
            }
            Text { font.family: root.plannerStyle.fontFamily; visible: plannerController.milestones.length === 0; Layout.fillWidth: true; text: qsTranslate("PlannerPanel", "No milestones yet."); color: root.plannerStyle.muted; horizontalAlignment: Text.AlignHCenter }
        }
    }
    PlannerDialog {
        id: milestoneEditor; modal: true; title: root.selectedMilestoneId ? qsTranslate("PlannerPanel", "Edit milestone") : qsTranslate("PlannerPanel", "New milestone")
        preferredWidth: 520
        contentItem: ColumnLayout {
            spacing: 8
            PlannerField { id: milestoneTitleField; Layout.fillWidth: true; placeholderText: qsTranslate("PlannerPanel", "Milestone title"); color: root.plannerStyle.text }
            PlannerTextArea { id: milestoneDescriptionField; Layout.fillWidth: true; Layout.preferredHeight: 76; placeholderText: qsTranslate("PlannerPanel", "Description"); color: root.plannerStyle.text; wrapMode: TextEdit.Wrap }
            GridLayout {
                Layout.fillWidth: true; columns: 2
                Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Start date"); color: root.plannerStyle.secondary }
                PlannerField { id: milestoneStartField; Layout.fillWidth: true; placeholderText: "YYYY-MM-DD" }
                Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Target date"); color: root.plannerStyle.secondary }
                PlannerField { id: milestoneDueField; Layout.fillWidth: true; placeholderText: "YYYY-MM-DD" }
                Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Status"); color: root.plannerStyle.secondary }
                PlannerCheckBox { id: milestoneCompletedField; text: qsTranslate("PlannerPanel", "Complete") }
            }
            Text { font.family: root.plannerStyle.fontFamily; id: milestoneMessage; visible: text.length > 0; Layout.fillWidth: true; color: root.plannerStyle.error; font.pixelSize: 10; wrapMode: Text.WordWrap }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PlannerButton { text: qsTranslate("PlannerPanel", "Cancel"); onClicked: milestoneEditor.close() }
                PlannerButton { text: qsTranslate("PlannerPanel", "Save milestone"); primary: true; onClicked: root.saveMilestoneEditor() }
            }
        }
    }
    PlannerDialog {
        id: removeMilestoneDialog; modal: true; title: qsTranslate("PlannerPanel", "Delete milestone?"); standardButtons: Dialog.Yes | Dialog.Cancel
        preferredWidth: 420
        contentItem: Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Tasks in this workspace will stay intact and be removed from the milestone."); color: root.plannerStyle.secondary; wrapMode: Text.WordWrap }
        onAccepted: root.removeSelectedMilestone()
    }
}
