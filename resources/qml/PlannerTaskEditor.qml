import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    required property var plannerStyle
    required property var plannerController
    required property QtObject taskState
    required property var statusKeys
    required property var statusLabels
    required property bool milestonesOpen
    property string editorTaskId: ""
    property var editorTaskRevision
    property bool editorDirty: false
    property string selectedDependencyId: ""
    property var selectedDependencyIds: []

    signal milestonesRequested()

    component PlannerButton: PlannerControls.PlannerButton { plannerStyle: root.plannerStyle }
    component PlannerCheckBox: PlannerControls.PlannerCheckBox { plannerStyle: root.plannerStyle }
    component PlannerComboBox: PlannerControls.PlannerComboBox { plannerStyle: root.plannerStyle }
    component PlannerDialog: PlannerControls.PlannerDialog { plannerStyle: root.plannerStyle }
    component PlannerField: PlannerControls.PlannerField { plannerStyle: root.plannerStyle }
    component PlannerTextArea: PlannerControls.PlannerTextArea { plannerStyle: root.plannerStyle }

    function openEditor(taskId) {
        plannerController.clearError()
        var data = taskId ? plannerController.taskDetails(taskId) : {
            taskId: "", title: "", description: "", status: "todo", completed: false,
            priority: "medium", difficulty: "", dueDate: "", startDate: "", estimatedMinutes: null,
            actualTrackedMinutes: 0, milestoneId: "", gitBranch: "", githubIssueUrl: "",
            githubPullRequestUrl: "", linkedServiceId: "", linkedBuildProfileId: "", linkedTestProfileId: "", notes: "", blockedReason: "", tags: [], subtasks: [], dependencyIds: []
        }
        if (!data || Object.keys(data).length === 0) return
        root.taskState.detail = data
        editorTaskId = data.taskId || ""
        editorTaskRevision = data.revision
        titleField.text = data.title || ""
        descriptionField.text = data.description || ""
        priorityBox.currentIndex = Math.max(0, ["low", "medium", "high"].indexOf(data.priority || "medium"))
        difficultyBox.currentIndex = Math.max(0, ["", "easy", "medium", "hard"].indexOf(data.difficulty || ""))
        completionBox.checked = !!data.completed
        statusBox.currentIndex = Math.max(0, statusKeys.indexOf(data.status || "todo"))
        startField.text = data.startDate || ""
        dueField.text = data.dueDate || ""
        estimateField.text = data.estimatedMinutes === undefined || data.estimatedMinutes === null ? "" : String(data.estimatedMinutes)
        milestoneBox.currentIndex = milestoneIndex(data.milestoneId || "")
        branchBox.currentIndex = branchOptionIndex(editorTaskId, data.gitBranch || "")
        serviceBox.currentIndex = serviceOptionIndex(editorTaskId, data.linkedServiceId || "")
        buildProfileBox.currentIndex = buildProfileOptionIndex(editorTaskId, data.linkedBuildProfileId || "")
        testProfileBox.currentIndex = testProfileOptionIndex(editorTaskId, data.linkedTestProfileId || "")
        issueField.text = data.githubIssueUrl || ""
        pullRequestField.text = data.githubPullRequestUrl || ""
        notesField.text = data.notes || ""
        blockedField.text = data.blockedReason || ""
        tagsField.text = (data.tags || []).join(", ")
        subtaskDraft.clear()
        var items = data.subtasks || []
        for (var i = 0; i < items.length; ++i)
            subtaskDraft.append({ subtaskKey: items[i].id || "", title: items[i].title || "", completed: !!items[i].completed })
        selectedDependencyIds = (data.dependencyIds || []).slice(0)
        dependencyBox.currentIndex = -1
        editorMessage.text = ""
        editorDirty = false
        editor.open()
    }
    function milestoneIndex(id) {
        if (!id) return 0
        for (var i = 0; i < plannerController.milestones.length; ++i)
            if (plannerController.milestones[i].id === id) return i + 1
        return 0
    }
    function branchOptionIndex(taskId, branch) {
        var options = editorBranchOptions(taskId)
        for (var i = 0; i < options.length; ++i)
            if (options[i].name === branch) return i
        return 0
    }
    function editorBranchOptions(taskId) {
        var options = [{ name: "", displayName: qsTranslate("PlannerPanel", "No branch"), exists: true }]
        var local = plannerController.branchOptions
        for (var i = 0; i < local.length; ++i) options.push(local[i])
        var associated = root.taskState.detail.gitBranch || ""
        var present = false
        for (var j = 0; j < local.length; ++j) if (local[j].name === associated) present = true
        if (taskId && associated && !present)
            options.push({ name: associated, displayName: qsTranslate("PlannerPanel", "%1 (missing)").arg(associated), exists: false })
        return options
    }
    function editorServiceOptions(taskId) {
        var options = [{ id: "", name: qsTranslate("PlannerPanel", "No linked service") }]
        var configured = plannerController.serviceOptions
        var present = false
        for (var i = 0; i < configured.length; ++i) {
            options.push(configured[i])
            if (configured[i].id === root.taskState.detail.linkedServiceId) present = true
        }
        if (taskId && root.taskState.detail.linkedServiceId && !present)
            options.push({ id: root.taskState.detail.linkedServiceId, name: qsTranslate("PlannerPanel", "Unavailable service · %1").arg(root.taskState.detail.linkedServiceId) })
        return options
    }
    function serviceOptionIndex(taskId, serviceId) {
        var options = editorServiceOptions(taskId)
        for (var i = 0; i < options.length; ++i) if (options[i].id === serviceId) return i
        return 0
    }
    function editorBuildProfileOptions(taskId, testProfile) {
        var options = [{ id: "", name: testProfile ? qsTranslate("PlannerPanel", "No linked test profile") : qsTranslate("PlannerPanel", "No linked build profile"), testAction: testProfile }]
        var configured = plannerController.buildProfileOptions || []
        var present = false
        for (var i = 0; i < configured.length; ++i) {
            if (!!configured[i].testAction !== testProfile) continue
            options.push(configured[i])
            if (configured[i].id === (testProfile ? root.taskState.detail.linkedTestProfileId : root.taskState.detail.linkedBuildProfileId)) present = true
        }
        var selectedId = testProfile ? root.taskState.detail.linkedTestProfileId : root.taskState.detail.linkedBuildProfileId
        if (taskId && selectedId && !present)
            options.push({ id: selectedId, name: qsTranslate("PlannerPanel", "Unavailable profile · %1").arg(selectedId), testAction: testProfile })
        return options
    }
    function buildProfileOptionIndex(taskId, profileId, testProfile) {
        var options = editorBuildProfileOptions(taskId, testProfile)
        for (var i = 0; i < options.length; ++i) if (options[i].id === profileId) return i
        return 0
    }
    function testProfileOptionIndex(taskId, profileId) { return buildProfileOptionIndex(taskId, profileId, true) }
    function dependencyTitle(id) {
        var choices = plannerController.dependencyChoices(editorTaskId)
        for (var i = 0; i < choices.length; ++i) if (choices[i].taskId === id) return choices[i].title
        return id
    }
    function requestEditorClose() {
        if (editorDirty) discardDialog.open()
        else editor.close()
    }
    function saveEditor() {
        var subtasks = []
        for (var i = 0; i < subtaskDraft.count; ++i) {
            var item = subtaskDraft.get(i)
            subtasks.push({ id: item.subtaskKey, title: item.title, completed: item.completed, position: i })
        }
        var values = {
            taskId: editorTaskId, title: titleField.text, description: descriptionField.text,
            priority: ["low", "medium", "high"][priorityBox.currentIndex],
            difficulty: ["", "easy", "medium", "hard"][difficultyBox.currentIndex],
            completed: completionBox.checked || statusBox.currentIndex === 4, status: statusKeys[statusBox.currentIndex],
            startDate: startField.text.trim(), dueDate: dueField.text.trim(),
            estimatedMinutes: estimateField.text.trim(),
            milestoneId: milestoneBox.currentValue || "",
            gitBranch: branchBox.currentValue || "", githubIssueUrl: issueField.text.trim(),
            githubPullRequestUrl: pullRequestField.text.trim(), linkedServiceId: serviceBox.currentValue || "",
            linkedBuildProfileId: buildProfileBox.currentValue || "", linkedTestProfileId: testProfileBox.currentValue || "", notes: notesField.text,
            blockedReason: blockedField.text, tags: tagsField.text, subtasks: subtasks,
            dependencyIds: selectedDependencyIds
        }
        if (editorTaskId) values.revision = editorTaskRevision
        if (plannerController.saveTask(values)) { editorDirty = false; editor.close() }
        else editorMessage.text = plannerController.error || qsTranslate("PlannerPanel", "Review the task details and try again.")
    }
    function sourceTypeText() { return (root.taskState.detail.sourceType || "local") === "local" ? qsTranslate("PlannerPanel", "Local") : qsTranslate("PlannerPanel", "Imported") }

    function setStatusIndex(index) { statusBox.currentIndex = index }
    function close() { editor.close() }

    PlannerDialog {
        id: editor
        objectName: "plannerTaskEditor"
        modal: true; title: editorTaskId.length ? qsTranslate("PlannerPanel", "Edit Planner task") : qsTranslate("PlannerPanel", "New Planner task")
        preferredWidth: 760; preferredHeight: 720
        closePolicy: Popup.NoAutoClose
        onOpened: { editorScroll.contentItem.contentY = 0; titleField.forceActiveFocus() }
        Shortcut { sequence: "Escape"; enabled: editor.opened && !discardDialog.visible && !root.milestonesOpen; onActivated: root.requestEditorClose() }
        contentItem: ColumnLayout {
            spacing: 12
            ScrollView {
                id: editorScroll
                objectName: "plannerTaskEditorScroll"
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                rightPadding: 12
                ScrollBar.vertical.policy: ScrollBar.AlwaysOn
                ColumnLayout {
                    width: editorScroll.availableWidth; spacing: 12
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "General"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    PlannerField { id: titleField; objectName: "plannerTaskTitle"; Layout.fillWidth: true; placeholderText: qsTranslate("PlannerPanel", "Task title"); Accessible.name: qsTranslate("PlannerPanel", "Task title"); onTextChanged: root.editorDirty = true }
                    PlannerTextArea { id: descriptionField; Layout.fillWidth: true; Layout.preferredHeight: 62; placeholderText: qsTranslate("PlannerPanel", "Description"); color: root.plannerStyle.text; wrapMode: TextEdit.Wrap; onTextChanged: root.editorDirty = true }
                    GridLayout {
                        Layout.fillWidth: true; columns: 2; columnSpacing: 18; rowSpacing: 8
                        Label { font.family: root.plannerStyle.fontFamily; Layout.preferredWidth: 120; text: qsTranslate("PlannerPanel", "Priority"); color: root.plannerStyle.secondary }
                        PlannerComboBox { id: priorityBox; objectName: "plannerTaskPriority"; Layout.fillWidth: true; Accessible.name: qsTranslate("PlannerPanel", "Priority"); model: [qsTranslate("PlannerPanel", "Low"), qsTranslate("PlannerPanel", "Medium"), qsTranslate("PlannerPanel", "High")]; onActivated: root.editorDirty = true }
                        Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Difficulty"); color: root.plannerStyle.secondary }
                        PlannerComboBox { id: difficultyBox; Layout.fillWidth: true; Accessible.name: qsTranslate("PlannerPanel", "Difficulty"); model: [qsTranslate("PlannerPanel", "Not set"), qsTranslate("PlannerPanel", "Easy"), qsTranslate("PlannerPanel", "Medium"), qsTranslate("PlannerPanel", "Hard")]; onActivated: root.editorDirty = true }
                        Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Kanban status"); color: root.plannerStyle.secondary }
                        PlannerComboBox { id: statusBox; Layout.fillWidth: true; Accessible.name: qsTranslate("PlannerPanel", "Kanban status"); model: root.statusLabels; onActivated: { completionBox.checked = index === 4; root.editorDirty = true } }
                        Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Completed"); color: root.plannerStyle.secondary }
                        PlannerCheckBox { id: completionBox; Accessible.name: qsTranslate("PlannerPanel", "Completed"); onToggled: { if (checked) statusBox.currentIndex = 4; else if (statusBox.currentIndex === 4) statusBox.currentIndex = 1; root.editorDirty = true } }
                    }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Dates and planning"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    GridLayout {
                        Layout.fillWidth: true; columns: 2; columnSpacing: 18; rowSpacing: 8
                        Label { font.family: root.plannerStyle.fontFamily; Layout.preferredWidth: 120; text: qsTranslate("PlannerPanel", "Start date"); color: root.plannerStyle.secondary }
                        PlannerField { id: startField; Layout.fillWidth: true; Accessible.name: qsTranslate("PlannerPanel", "Start date"); placeholderText: "YYYY-MM-DD"; onTextChanged: root.editorDirty = true }
                        Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Due date"); color: root.plannerStyle.secondary }
                        PlannerField { id: dueField; Layout.fillWidth: true; Accessible.name: qsTranslate("PlannerPanel", "Due date"); placeholderText: "YYYY-MM-DD"; onTextChanged: root.editorDirty = true }
                        Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Estimated minutes"); color: root.plannerStyle.secondary }
                        PlannerField {
                            id: estimateField; Layout.fillWidth: true; Accessible.name: qsTranslate("PlannerPanel", "Estimated minutes"); placeholderText: qsTranslate("PlannerPanel", "Optional")
                            validator: IntValidator { bottom: 0 }
                            onTextChanged: root.editorDirty = true
                        }
                        Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Time recorded"); color: root.plannerStyle.secondary }
                        Label { font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true; text: qsTranslate("PlannerPanel", "%1 minutes · manage entries in task details").arg(root.taskState.detail.actualTrackedMinutes || 0); color: root.plannerStyle.muted; wrapMode: Text.WordWrap }
                        Label { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Milestone"); color: root.plannerStyle.secondary }
                        PlannerComboBox {
                            id: milestoneBox; Layout.fillWidth: true
                            model: [{ id: "", title: qsTranslate("PlannerPanel", "No milestone") }].concat(plannerController.milestones)
                            textRole: "title"; valueRole: "id"; onActivated: root.editorDirty = true
                        }
                    }
                    PlannerButton { text: qsTranslate("PlannerPanel", "Manage milestones…"); onClicked: root.milestonesRequested() }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Organization"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    PlannerField { id: tagsField; Layout.fillWidth: true; placeholderText: qsTranslate("PlannerPanel", "Tags, separated by commas"); color: root.plannerStyle.text; onTextChanged: root.editorDirty = true }
                    RowLayout {
                        Layout.fillWidth: true
                        Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Subtasks"); color: root.plannerStyle.secondary; Layout.fillWidth: true }
                        PlannerButton { text: qsTranslate("PlannerPanel", "＋ Add subtask"); onClicked: { subtaskDraft.append({ subtaskKey: "", title: "", completed: false }); root.editorDirty = true } }
                    }
                    ListView {
                        Layout.fillWidth: true; Layout.preferredHeight: Math.min(150, Math.max(42, contentHeight)); clip: true; spacing: 3
                        model: ListModel { id: subtaskDraft }
                        delegate: RowLayout {
                            required property int index; required property string subtaskKey; required property string title; required property bool completed
                            width: ListView.view.width
                            PlannerCheckBox { checked: completed; onToggled: { subtaskDraft.setProperty(index, "completed", checked); root.editorDirty = true } }
                            PlannerField { Layout.fillWidth: true; text: title; placeholderText: qsTranslate("PlannerPanel", "Subtask"); color: root.plannerStyle.text; onTextChanged: { subtaskDraft.setProperty(index, "title", text); root.editorDirty = true } }
                            PlannerButton { compact: true; text: "×"; Accessible.name: qsTranslate("PlannerPanel", "Remove subtask"); onClicked: { subtaskDraft.remove(index); root.editorDirty = true } }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        PlannerComboBox { id: dependencyBox; Layout.fillWidth: true; model: plannerController.dependencyChoices(editorTaskId); textRole: "title"; valueRole: "taskId"; onActivated: root.selectedDependencyId = currentValue }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Add dependency"); enabled: dependencyBox.currentIndex >= 0; onClicked: { var id = dependencyBox.currentValue; if (id && root.selectedDependencyIds.indexOf(id) < 0) { root.selectedDependencyIds = root.selectedDependencyIds.concat([id]); root.editorDirty = true } dependencyBox.currentIndex = -1 } }
                    }
                    Flow {
                        Layout.fillWidth: true; spacing: 5
                        Repeater {
                            model: root.selectedDependencyIds
                            delegate: Rectangle {
                                required property int index
                                required property string modelData
                                radius: 0; color: root.plannerStyle.activeSurface; implicitWidth: dependencyName.implicitWidth + 34; implicitHeight: 26
                                RowLayout {
                                    anchors.fill: parent; anchors.leftMargin: 8
                                    Text { font.family: root.plannerStyle.fontFamily; id: dependencyName; text: root.dependencyTitle(modelData); color: root.plannerStyle.secondary; font.pixelSize: 9; Layout.fillWidth: true }
                                    PlannerButton { compact: true; text: "×"; onClicked: { var next = root.selectedDependencyIds.slice(0); next.splice(index, 1); root.selectedDependencyIds = next; root.editorDirty = true } }
                                }
                            }
                        }
                    }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Development"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    PlannerComboBox {
                        id: branchBox; Layout.fillWidth: true; enabled: !plannerController.branchLoading
                        model: root.editorBranchOptions(editorTaskId)
                        textRole: "displayName"; valueRole: "name"
                        onActivated: root.editorDirty = true
                    }
                    PlannerComboBox {
                        id: serviceBox; Layout.fillWidth: true
                        model: root.editorServiceOptions(editorTaskId)
                        textRole: "name"; valueRole: "id"
                        onActivated: root.editorDirty = true
                    }
                    PlannerComboBox {
                        id: buildProfileBox; Layout.fillWidth: true
                        model: root.editorBuildProfileOptions(editorTaskId, false)
                        textRole: "name"; valueRole: "id"
                        onActivated: root.editorDirty = true
                    }
                    PlannerComboBox {
                        id: testProfileBox; Layout.fillWidth: true
                        model: root.editorBuildProfileOptions(editorTaskId, true)
                        textRole: "name"; valueRole: "id"
                        onActivated: root.editorDirty = true
                    }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Starting a linked service requires an explicit click. Task text is never used as a command."); color: root.plannerStyle.muted; font.pixelSize: 9; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Text { font.family: root.plannerStyle.fontFamily; visible: plannerController.branchLoading; text: qsTranslate("PlannerPanel", "Loading local branches…"); color: root.plannerStyle.muted; font.pixelSize: 9 }
                    PlannerField { id: issueField; Layout.fillWidth: true; placeholderText: qsTranslate("PlannerPanel", "GitHub Issue URL"); color: root.plannerStyle.text; onTextChanged: root.editorDirty = true }
                    PlannerField { id: pullRequestField; Layout.fillWidth: true; placeholderText: qsTranslate("PlannerPanel", "GitHub Pull Request URL"); color: root.plannerStyle.text; onTextChanged: root.editorDirty = true }
                    PlannerField { id: blockedField; Layout.fillWidth: true; placeholderText: qsTranslate("PlannerPanel", "Blocked reason (optional)"); color: root.plannerStyle.text; onTextChanged: root.editorDirty = true }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Planner notes"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    PlannerTextArea { id: notesField; Layout.fillWidth: true; Layout.preferredHeight: 84; placeholderText: qsTranslate("PlannerPanel", "Developer notes, separate from the task description"); color: root.plannerStyle.text; wrapMode: TextEdit.Wrap; onTextChanged: root.editorDirty = true }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border; visible: editorTaskId.length > 0 }
                    Text { font.family: root.plannerStyle.fontFamily; visible: editorTaskId.length > 0; text: qsTranslate("PlannerPanel", "Source information"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text {
                        font.family: root.plannerStyle.fontFamily
                        visible: editorTaskId.length > 0
                        Layout.fillWidth: true
                        text: editorTaskId.length === 0 ? "" : qsTranslate("PlannerPanel", "%1 task · created %2 · updated %3%4")
                            .arg(sourceTypeText()).arg(root.taskState.detail.createdAt || "—").arg(root.taskState.detail.updatedAt || "—")
                    .arg((root.taskState.detail.sourceType || "local") === "local" ? "" : qsTranslate("PlannerPanel", " · source %1 / %2 · revision %3 · created %4 · updated %5 · imported %6")
                                .arg(root.taskState.detail.sourceProfileIdentity || "—").arg(root.taskState.detail.sourceTaskId || "—").arg(root.taskState.detail.sourceRevision || "—")
                                .arg(root.taskState.detail.sourceCreatedAt || "—").arg(root.taskState.detail.sourceUpdatedAt || "—").arg(root.taskState.detail.importedAt || "—"))
                        color: root.plannerStyle.muted; font.pixelSize: 9; wrapMode: Text.WordWrap
                    }
                }
            }
            Text { font.family: root.plannerStyle.fontFamily; id: editorMessage; visible: text.length > 0; Layout.fillWidth: true; color: root.plannerStyle.error; font.pixelSize: 10; wrapMode: Text.WordWrap }
            RowLayout {
                objectName: "plannerTaskEditorActions"
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PlannerButton { text: qsTranslate("PlannerPanel", "Cancel"); onClicked: root.requestEditorClose() }
                PlannerButton {
                    text: qsTranslate("PlannerPanel", "Save task"); enabled: plannerController.hasWorkspace; onClicked: root.saveEditor()
                    primary: true
                }
            }
        }
    }

    PlannerDialog {
        id: discardDialog; modal: true; title: qsTranslate("PlannerPanel", "Discard unsaved changes?"); standardButtons: Dialog.Discard | Dialog.Cancel
        objectName: "plannerDiscardDialog"
        preferredWidth: 420
        contentItem: Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Your changes to this task will be lost."); color: root.plannerStyle.secondary; font.pixelSize: 12; wrapMode: Text.WordWrap }
        onDiscarded: { root.editorDirty = false; editor.close(); close() }
        onRejected: titleField.forceActiveFocus()
    }
}
