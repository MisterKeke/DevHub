import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    required property var plannerStyle
    required property var plannerController
    required property QtObject taskState
    property string activityFilter: "all"
    property var selectedGitCommitShas: []
    property var noteCandidates: []
    property string selectedTaskToDelete: ""

    signal editRequested(string taskId)

    component PlannerButton: PlannerControls.PlannerButton { plannerStyle: root.plannerStyle }
    component PlannerDialog: PlannerControls.PlannerDialog { plannerStyle: root.plannerStyle }
    component PlannerField: PlannerControls.PlannerField { plannerStyle: root.plannerStyle }

    function actionIsStarting() {
        var runs = root.taskState.detail.actionRuns || []
        for (var i = 0; i < runs.length; ++i) if (!runs[i].finished) return true
        return false
    }
    function refreshDetails(taskId) {
        var data = plannerController.taskDetails(taskId)
        if (!data || !data.taskId) return
        data.timeEntries = plannerController.timeEntries(taskId)
        data.linkedNotes = plannerController.linkedNotes(taskId)
        data.activity = plannerController.activityEvents(taskId, activityFilter)
        data.gitAssociations = plannerController.gitCommitAssociations(taskId)
        root.taskState.detail = data
    }
    function refreshActivity() {
        if (!root.taskState.detail || !root.taskState.detail.taskId) return
        root.taskState.detail.activity = plannerController.activityEvents(root.taskState.detail.taskId, activityFilter)
        root.taskState.detail.gitAssociations = plannerController.gitCommitAssociations(root.taskState.detail.taskId)
    }
    function toggleGitCommitSelection(sha, selected) {
        var values = selectedGitCommitShas.slice(0)
        var index = values.indexOf(sha)
        if (selected && index < 0) values.push(sha)
        else if (!selected && index >= 0) values.splice(index, 1)
        selectedGitCommitShas = values
    }
    function linkSelectedGitCommits() {
        if (!plannerController.linkSuggestedGitCommits(root.taskState.detail.taskId, selectedGitCommitShas)) {
            detailsMessage.text = plannerController.error || qsTranslate("PlannerPanel", "The selected commits could not be linked.")
            return
        }
        selectedGitCommitShas = []
        refreshDetails(root.taskState.detail.taskId)
        detailsMessage.text = ""
    }
    function refreshNoteCandidates() {
        if (root.taskState.detail && root.taskState.detail.taskId)
            noteCandidates = plannerController.searchNotesForLink(root.taskState.detail.taskId, noteSearchField.text)
        else noteCandidates = []
    }
    function openNotePicker() {
        noteSearchField.clear()
        refreshNoteCandidates()
        notePickerMessage.text = ""
        notePicker.open()
        noteSearchField.forceActiveFocus()
    }
    function linkPickerNote(noteId) {
        if (plannerController.linkNoteToTask(root.taskState.detail.taskId, noteId)) {
            refreshDetails(root.taskState.detail.taskId)
            refreshNoteCandidates()
            notePickerMessage.text = qsTranslate("PlannerPanel", "Note linked to this task.")
        } else notePickerMessage.text = plannerController.error || qsTranslate("PlannerPanel", "The note could not be linked.")
    }
    function unlinkTaskNote(noteId) {
        if (plannerController.unlinkNoteFromTask(root.taskState.detail.taskId, noteId)) refreshDetails(root.taskState.detail.taskId)
        else detailsMessage.text = plannerController.error || qsTranslate("PlannerPanel", "The note could not be unlinked.")
    }
    function openTaskNote(noteId) {
        if (!plannerController.openLinkedNote(root.taskState.detail.taskId, noteId))
            detailsMessage.text = plannerController.error || qsTranslate("PlannerPanel", "The note could not be opened.")
    }
    function milestoneTitle(id) {
        for (var i = 0; i < plannerController.milestones.length; ++i)
            if (plannerController.milestones[i].id === id) return plannerController.milestones[i].title
        return id
    }
    function branchIsPresent(branch) {
        if (!branch) return false
        var options = plannerController.branchOptions
        for (var i = 0; i < options.length; ++i) if (options[i].name === branch) return true
        return false
    }
    function openDetails(taskId) {
        if (!root.taskState.detail || root.taskState.detail.taskId !== taskId) selectedGitCommitShas = []
        refreshDetails(taskId)
        if (root.taskState.detail && root.taskState.detail.taskId) detailsDialog.open()
    }
    function editFromDetails() { var id = root.taskState.detail.taskId; detailsDialog.close(); editRequested(id) }
    function requestDelete(taskId) { selectedTaskToDelete = taskId; deleteDialog.open() }
    function confirmDelete() {
        if (plannerController.removeTask(selectedTaskToDelete)) { selectedTaskToDelete = ""; deleteDialog.close(); detailsDialog.close() }
    }


    function closeDetails() { detailsDialog.close() }
    function closeDeleteConfirmation() { deleteDialog.close() }

    PlannerDialog {
        id: detailsDialog; modal: true; title: qsTranslate("PlannerPanel", "Task details"); standardButtons: Dialog.Close
        objectName: "plannerTaskDetails"
        preferredWidth: 700; preferredHeight: 680
        contentItem: ColumnLayout {
            spacing: 8
            ScrollView {
                id: detailsScroll
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ColumnLayout {
                    width: detailsScroll.availableWidth; spacing: 9
                    Text { font.family: root.plannerStyle.fontFamily; text: root.taskState.detail.title || ""; color: root.plannerStyle.text; font.pixelSize: 18; font.weight: Font.DemiBold; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "General"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text { font.family: root.plannerStyle.fontFamily; text: root.taskState.detail.description || qsTranslate("PlannerPanel", "No description."); color: root.plannerStyle.secondary; font.pixelSize: 11; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "%1 · %2 priority · %3 difficulty · due %4").arg(root.taskState.detail.statusLabel || "").arg(root.taskState.detail.priority || "").arg(root.taskState.detail.difficulty || qsTranslate("PlannerPanel", "not set")).arg(root.taskState.detail.dueDate || qsTranslate("PlannerPanel", "no date")); color: root.plannerStyle.muted; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Tags: %1 · subtasks %2/%3").arg((root.taskState.detail.tags || []).join(", ") || qsTranslate("PlannerPanel", "none")).arg(root.taskState.detail.completedSubtaskCount || 0).arg(root.taskState.detail.subtaskCount || 0); color: root.plannerStyle.secondary; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Planning and milestones"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Estimated %1 min · recorded %2 min · milestone %3").arg(root.taskState.detail.estimatedMinutes === undefined || root.taskState.detail.estimatedMinutes === null ? qsTranslate("PlannerPanel", "not set") : root.taskState.detail.estimatedMinutes).arg(root.taskState.detail.actualTrackedMinutes || 0).arg(root.taskState.detail.milestoneId ? root.milestoneTitle(root.taskState.detail.milestoneId) : qsTranslate("PlannerPanel", "none")); color: root.plannerStyle.secondary; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    RowLayout {
                        Layout.fillWidth: true
                        Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Development history"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold; Layout.fillWidth: true }
                        ComboBox {
                            id: activityFilterBox
                            model: [
                                { label: qsTranslate("PlannerPanel", "All activity"), value: "all" },
                                { label: qsTranslate("PlannerPanel", "Git"), value: "git" },
                                { label: qsTranslate("PlannerPanel", "Task changes"), value: "task" },
                                { label: qsTranslate("PlannerPanel", "Services"), value: "services" },
                                { label: qsTranslate("PlannerPanel", "Builds/tests"), value: "builds" }
                            ]
                            textRole: "label"; valueRole: "value"
                            currentIndex: 0
                            onActivated: { root.activityFilter = currentValue; root.refreshActivity() }
                            Layout.preferredWidth: 145
                        }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Refresh Git"); enabled: !!plannerController.hasWorkspace; onClicked: { root.selectedGitCommitShas = []; plannerController.refreshGitActivity(root.taskState.detail.taskId) } }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Browse local commits"); enabled: !!plannerController.hasWorkspace; onClicked: { root.selectedGitCommitShas = []; plannerController.refreshGitActivity(root.taskState.detail.taskId, true) } }
                    }
                    Text {
                        font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true
                        text: qsTranslate("PlannerPanel", "Task reference: %1 · Use this stable ID in commit messages.").arg(typeof plannerController.taskReferenceForTask === "function" ? plannerController.taskReferenceForTask(root.taskState.detail.taskId) : "")
                        color: root.plannerStyle.muted; font.pixelSize: 9; wrapMode: Text.WordWrap
                    }
                    Text {
                        font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true
                        visible: typeof plannerController.gitActivityStatus === "string" && plannerController.gitActivityStatus.length > 0
                        text: typeof plannerController.gitActivityStatus === "string" ? plannerController.gitActivityStatus : ""; color: root.plannerStyle.secondary; font.pixelSize: 9; wrapMode: Text.WordWrap
                    }
                    Text {
                        font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true
                        visible: (root.taskState.detail.activity || []).length === 0
                        text: qsTranslate("PlannerPanel", "No activity in this filter yet. Saved Planner changes appear here; refresh Git to review commit associations.")
                        color: root.plannerStyle.muted; font.pixelSize: 9; wrapMode: Text.WordWrap
                    }
                    Repeater {
                        model: root.taskState.detail.activity || []
                        delegate: ColumnLayout {
                            required property var modelData
                            property bool expanded: false
                            Layout.fillWidth: true; spacing: 2
                            RowLayout {
                                Layout.fillWidth: true; spacing: 6
                                Text { font.family: root.plannerStyle.fontFamily; text: modelData.eventType.startsWith("git.") ? "⑂" : modelData.eventType.startsWith("service.") ? "⚙" : modelData.eventType.startsWith("pr.") ? "↗" : "•"; color: root.plannerStyle.info; font.pixelSize: 12 }
                                Text { font.family: root.plannerStyle.fontFamily; text: modelData.occurredAt; color: root.plannerStyle.muted; font.pixelSize: 9 }
                                Text { font.family: root.plannerStyle.fontFamily; text: modelData.origin; color: root.plannerStyle.warning; font.pixelSize: 9 }
                                Text { font.family: root.plannerStyle.fontFamily; text: modelData.description; color: root.plannerStyle.text; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                                PlannerButton { visible: modelData.externalRefType === "git-commit" && modelData.eventType === "git.commit"; text: qsTranslate("PlannerPanel", "Open"); compact: true; onClicked: plannerController.openGitCommit(root.taskState.detail.taskId, modelData.externalRefId) }
                                PlannerButton { visible: modelData.externalRefType === "url" && !!modelData.externalRefId; text: qsTranslate("PlannerPanel", "Open PR"); compact: true; onClicked: plannerController.openGitHubUrl(modelData.externalRefId) }
                                PlannerButton { visible: modelData.externalRefType === "note" && modelData.eventType === "note.linked"; text: qsTranslate("PlannerPanel", "Open note"); compact: true; onClicked: plannerController.openLinkedNote(root.taskState.detail.taskId, modelData.externalRefId) }
                                PlannerButton { visible: modelData.origin === "service" && !!modelData.logReference; text: qsTranslate("PlannerPanel", "Logs"); compact: true; enabled: !!root.taskState.detail.linkedServiceAvailable; onClicked: plannerController.openLinkedServiceLogs(root.taskState.detail.taskId) }
                                PlannerButton { text: expanded ? "⌃" : "⌄"; compact: true; Accessible.name: qsTranslate("PlannerPanel", "Toggle activity details"); onClicked: expanded = !expanded }
                            }
                            Text {
                                visible: parent.expanded; Layout.fillWidth: true; leftPadding: 18
                                text: modelData.observedAt ? qsTranslate("PlannerPanel", "DevHub observed this at %1\n%2").arg(modelData.observedAt).arg(modelData.metadata || "") : (modelData.metadata || "")
                                color: root.plannerStyle.muted; font.family: root.plannerStyle.fontFamily; font.pixelSize: 9; wrapMode: Text.Wrap
                            }
                        }
                    }
                    Text { font.family: root.plannerStyle.fontFamily; visible: (root.taskState.detail.activity || []).length >= 50; text: qsTranslate("PlannerPanel", "Showing the latest 50 events."); color: root.plannerStyle.muted; font.pixelSize: 9 }
                    Text { font.family: root.plannerStyle.fontFamily; visible: (plannerController.gitCommitSuggestions || []).length > 0; text: qsTranslate("PlannerPanel", "Suggested commits · review before linking"); color: root.plannerStyle.secondary; font.pixelSize: 10; font.weight: Font.DemiBold }
                    RowLayout {
                        Layout.fillWidth: true
                        Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "%1 commit(s) selected").arg(root.selectedGitCommitShas.length); color: root.plannerStyle.muted; font.pixelSize: 9; Layout.fillWidth: true }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Link selected"); enabled: root.selectedGitCommitShas.length > 0; compact: true; onClicked: root.linkSelectedGitCommits() }
                    }
                    Repeater {
                        model: plannerController.gitCommitSuggestions || []
                        delegate: RowLayout {
                            required property var modelData
                            Layout.fillWidth: true; spacing: 5
                            CheckBox {
                                checked: root.selectedGitCommitShas.indexOf(modelData.sha) >= 0
                                onToggled: root.toggleGitCommitSelection(modelData.sha, checked)
                                Accessible.name: qsTranslate("PlannerPanel", "Select commit %1").arg(modelData.shortSha)
                            }
                            Text { font.family: root.plannerStyle.fontFamily; text: modelData.shortSha; color: root.plannerStyle.info; font.pixelSize: 9 }
                            Text { font.family: root.plannerStyle.fontFamily; text: modelData.subject; color: root.plannerStyle.text; font.pixelSize: 9; elide: Text.ElideRight; Layout.fillWidth: true }
                            Text { font.family: root.plannerStyle.fontFamily; text: modelData.branch || qsTranslate("PlannerPanel", "local history"); color: root.plannerStyle.muted; font.pixelSize: 8; elide: Text.ElideMiddle }
                            PlannerButton { text: qsTranslate("PlannerPanel", "Link"); compact: true; onClicked: { if (plannerController.linkSuggestedGitCommit(root.taskState.detail.taskId, modelData.sha)) root.refreshDetails(root.taskState.detail.taskId); detailsMessage.text = plannerController.error } }
                        }
                    }
                    Repeater {
                        model: root.taskState.detail.gitAssociations || []
                        delegate: RowLayout {
                            required property var modelData
                            Layout.fillWidth: true; spacing: 5
                            Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Linked %1 · %2 · %3 · %4").arg(modelData.shortSha).arg(modelData.subject).arg(modelData.source).arg(modelData.availability === "reachable" ? qsTranslate("PlannerPanel", "reachable") : qsTranslate("PlannerPanel", "unavailable")); color: modelData.availability === "reachable" ? root.plannerStyle.secondary : root.plannerStyle.warning; font.pixelSize: 9; elide: Text.ElideRight; Layout.fillWidth: true }
                            PlannerButton { text: qsTranslate("PlannerPanel", "Open"); compact: true; onClicked: plannerController.openGitCommit(root.taskState.detail.taskId, modelData.sha) }
                            PlannerButton { text: qsTranslate("PlannerPanel", "Unlink"); compact: true; onClicked: { if (plannerController.unlinkGitCommit(root.taskState.detail.taskId, modelData.sha)) root.refreshDetails(root.taskState.detail.taskId); detailsMessage.text = plannerController.error } }
                        }
                    }
                    Text { font.family: root.plannerStyle.fontFamily; visible: (root.taskState.detail.gitAssociations || []).length === 0; text: qsTranslate("PlannerPanel", "No commits are linked yet."); color: root.plannerStyle.muted; font.pixelSize: 9 }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Git and GitHub"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    RowLayout {
                        Layout.fillWidth: true
                        Text { font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true; text: root.taskState.detail.gitBranch ? qsTranslate("PlannerPanel", "%1 · %2").arg(root.taskState.detail.gitBranch).arg(root.branchIsPresent(root.taskState.detail.gitBranch) ? qsTranslate("PlannerPanel", "exists") : qsTranslate("PlannerPanel", "missing")) : qsTranslate("PlannerPanel", "No branch associated"); color: root.branchIsPresent(root.taskState.detail.gitBranch) ? root.plannerStyle.info : root.plannerStyle.warning; font.pixelSize: 10; elide: Text.ElideMiddle }
                        PlannerButton { visible: !!root.taskState.detail.gitBranch; text: qsTranslate("PlannerPanel", "Open in Git"); onClicked: plannerController.openGitBranch(root.taskState.detail.gitBranch) }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        PlannerButton { visible: !!root.taskState.detail.githubIssueUrl; text: qsTranslate("PlannerPanel", "Open Issue"); onClicked: plannerController.openGitHubUrl(root.taskState.detail.githubIssueUrl) }
                        PlannerButton { visible: !!root.taskState.detail.githubPullRequestUrl; text: qsTranslate("PlannerPanel", "Open Pull Request"); onClicked: plannerController.openGitHubUrl(root.taskState.detail.githubPullRequestUrl) }
                    }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Development actions"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text { font.family: root.plannerStyle.fontFamily; text: root.taskState.detail.linkedServiceId ? (root.taskState.detail.linkedServiceAvailable ? qsTranslate("PlannerPanel", "Linked service · %1").arg(root.taskState.detail.serviceName) : qsTranslate("PlannerPanel", "Linked service is unavailable in the active workspace.")) : qsTranslate("PlannerPanel", "No configured service is linked to this task."); color: root.taskState.detail.linkedServiceAvailable ? root.plannerStyle.secondary : root.plannerStyle.muted; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Text { font.family: root.plannerStyle.fontFamily; text: root.taskState.detail.linkedBuildProfileId ? (root.taskState.detail.linkedBuildProfileAvailable ? qsTranslate("PlannerPanel", "Build profile · %1").arg(root.taskState.detail.buildProfileName) : qsTranslate("PlannerPanel", "Linked build profile is unavailable in the active workspace.")) : qsTranslate("PlannerPanel", "No build profile is linked to this task."); color: root.taskState.detail.linkedBuildProfileAvailable ? root.plannerStyle.secondary : root.plannerStyle.muted; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Text { font.family: root.plannerStyle.fontFamily; text: root.taskState.detail.linkedTestProfileId ? (root.taskState.detail.linkedTestProfileAvailable ? qsTranslate("PlannerPanel", "Test profile · %1").arg(root.taskState.detail.testProfileName) : qsTranslate("PlannerPanel", "Linked test profile is unavailable in the active workspace.")) : qsTranslate("PlannerPanel", "No test profile is linked to this task."); color: root.taskState.detail.linkedTestProfileAvailable ? root.plannerStyle.secondary : root.plannerStyle.muted; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Flow {
                        Layout.fillWidth: true; spacing: 6
                        PlannerButton { text: qsTranslate("PlannerPanel", "Open Git"); enabled: !!plannerController.hasWorkspace; onClicked: plannerController.openGitModule() }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Repository folder"); enabled: !!plannerController.hasWorkspace && !!root.taskState.detail.workspaceId; onClicked: plannerController.openWorkspaceFolder() }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Workspace notes"); enabled: !!plannerController.hasWorkspace; onClicked: plannerController.openWorkspaceNotes() }
                        PlannerButton { text: qsTranslate("PlannerPanel", "View service"); enabled: !!root.taskState.detail.linkedServiceAvailable; onClicked: plannerController.openLinkedService(root.taskState.detail.taskId) }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Related logs"); enabled: !!root.taskState.detail.linkedServiceAvailable; onClicked: plannerController.openLinkedServiceLogs(root.taskState.detail.taskId) }
                        PlannerButton { visible: !!root.taskState.detail.linkedBuildProfileAvailable; text: qsTranslate("PlannerPanel", "Build project"); onClicked: { plannerController.runLinkedBuildProfile(root.taskState.detail.taskId); detailsMessage.text = plannerController.error || "" } }
                        PlannerButton { visible: !!root.taskState.detail.linkedTestProfileAvailable; text: qsTranslate("PlannerPanel", "Run associated tests"); onClicked: { plannerController.runLinkedTestProfile(root.taskState.detail.taskId); detailsMessage.text = plannerController.error || "" } }
                        PlannerButton { visible: !!root.taskState.detail.linkedTestProfileId; text: qsTranslate("PlannerPanel", "View last test result"); onClicked: plannerController.viewLastBuildTestResult(root.taskState.detail.taskId) }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        PlannerButton { visible: !root.actionIsStarting(); enabled: !!root.taskState.detail.linkedServiceAvailable; text: qsTranslate("PlannerPanel", "Start linked service"); onClicked: { plannerController.startLinkedService(root.taskState.detail.taskId); root.refreshDetails(root.taskState.detail.taskId); detailsMessage.text = plannerController.error } }
                        PlannerButton { visible: root.actionIsStarting(); text: qsTranslate("PlannerPanel", "Cancel start"); onClicked: { plannerController.cancelLinkedServiceStart(root.taskState.detail.taskId); detailsMessage.text = plannerController.error } }
                        Text { font.family: root.plannerStyle.fontFamily; visible: !root.taskState.detail.linkedServiceAvailable; text: qsTranslate("PlannerPanel", "Choose an existing service in the Development section to enable service actions."); color: root.plannerStyle.muted; font.pixelSize: 9; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    }
                    Repeater {
                        model: root.taskState.detail.actionRuns || []
                        delegate: RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            Text { font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true; text: qsTranslate("PlannerPanel", "%1 · %2 · %3 ms%4").arg(modelData.status).arg(modelData.startedAt).arg(modelData.durationMs).arg(modelData.errorSummary ? " · " + modelData.errorSummary : ""); color: modelData.succeeded ? root.plannerStyle.success : modelData.finished ? root.plannerStyle.error : root.plannerStyle.info; font.pixelSize: 9; wrapMode: Text.WordWrap }
                            PlannerButton { visible: !!modelData.logReference; text: qsTranslate("PlannerPanel", "Logs"); enabled: !!root.taskState.detail.linkedServiceAvailable; onClicked: plannerController.openLinkedServiceLogs(root.taskState.detail.taskId) }
                        }
                    }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    RowLayout {
                        Layout.fillWidth: true
                        Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Linked Notes (%1)").arg((root.taskState.detail.linkedNotes || []).length); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold; Layout.fillWidth: true }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Link Existing Note"); enabled: !!plannerController.hasWorkspace; onClicked: root.openNotePicker() }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Create & Link Note"); enabled: !!plannerController.hasWorkspace; onClicked: { plannerController.requestCreateAndLinkNote(root.taskState.detail.taskId); detailsMessage.text = plannerController.error || ""; detailsDialog.close() } }
                    }
                    Repeater {
                        model: (root.taskState.detail.linkedNotes || []).slice(0, 8)
                        delegate: RowLayout {
                            required property var modelData
                            Layout.fillWidth: true; spacing: 7
                            Text { font.family: root.plannerStyle.fontFamily; text: "▧"; color: root.plannerStyle.info; font.pixelSize: 13 }
                            ColumnLayout {
                                Layout.fillWidth: true; spacing: 1
                                Text { font.family: root.plannerStyle.fontFamily; text: modelData.title; color: root.plannerStyle.text; font.pixelSize: 10; elide: Text.ElideRight; Layout.fillWidth: true }
                                Text { font.family: root.plannerStyle.fontFamily; text: modelData.trashed ? qsTranslate("PlannerPanel", "Unavailable · in Trash") : (modelData.folderPath || qsTranslate("PlannerPanel", "Workspace Notes")); color: modelData.trashed ? root.plannerStyle.warning : root.plannerStyle.muted; font.pixelSize: 9; elide: Text.ElideMiddle; Layout.fillWidth: true }
                            }
                            PlannerButton { text: qsTranslate("PlannerPanel", "Open"); enabled: !!modelData.available; Accessible.name: qsTranslate("PlannerPanel", "Open linked note %1").arg(modelData.title); onClicked: root.openTaskNote(modelData.noteId) }
                            PlannerButton { compact: true; text: "×"; Accessible.name: qsTranslate("PlannerPanel", "Unlink note %1").arg(modelData.title); onClicked: root.unlinkTaskNote(modelData.noteId) }
                        }
                    }
                    Text { font.family: root.plannerStyle.fontFamily; visible: (root.taskState.detail.linkedNotes || []).length === 0; text: qsTranslate("PlannerPanel", "No notes are linked to this task."); color: root.plannerStyle.muted; font.pixelSize: 9 }
                    Text { font.family: root.plannerStyle.fontFamily; visible: (root.taskState.detail.linkedNotes || []).length > 8; text: qsTranslate("PlannerPanel", "Showing the first 8 of %1 linked notes.").arg((root.taskState.detail.linkedNotes || []).length); color: root.plannerStyle.muted; font.pixelSize: 9 }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Dependencies"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text { font.family: root.plannerStyle.fontFamily; visible: !!root.taskState.detail.blockedByDependency || !!root.taskState.detail.blockedReason; text: root.taskState.detail.blockedByDependency ? qsTranslate("PlannerPanel", "Blocked by incomplete prerequisite: %1").arg((root.taskState.detail.incompletePrerequisiteTitles || []).join(", ")) : qsTranslate("PlannerPanel", "Blocked: %1").arg(root.taskState.detail.blockedReason || ""); color: root.plannerStyle.warning; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Prerequisites: %1").arg((root.taskState.detail.prerequisiteTitles || []).join(", ") || qsTranslate("PlannerPanel", "none")); color: root.plannerStyle.secondary; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Dependent tasks: %1").arg((root.taskState.detail.dependentTaskTitles || []).join(", ") || qsTranslate("PlannerPanel", "none")); color: root.plannerStyle.secondary; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Planner notes"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text { font.family: root.plannerStyle.fontFamily; text: root.taskState.detail.notes || qsTranslate("PlannerPanel", "No developer notes."); color: root.plannerStyle.secondary; font.pixelSize: 10; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "Time tracking · %1 min total").arg(root.taskState.detail.actualTrackedMinutes || 0); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Repeater {
                        model: root.taskState.detail.timeEntries || []
                        delegate: RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            Text { font.family: root.plannerStyle.fontFamily; Layout.fillWidth: true; text: qsTranslate("PlannerPanel", "%1 min · %2 · %3").arg(modelData.durationMinutes).arg(modelData.note || qsTranslate("PlannerPanel", "No note")).arg(modelData.recordedAt || ""); color: root.plannerStyle.secondary; font.pixelSize: 9; wrapMode: Text.WordWrap }
                            PlannerButton { compact: true; text: "×"; Accessible.name: qsTranslate("PlannerPanel", "Remove time entry"); onClicked: { if (plannerController.removeTimeEntry(root.taskState.detail.taskId, modelData.id)) root.refreshDetails(root.taskState.detail.taskId); detailsMessage.text = plannerController.error } }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        PlannerField {
                            id: timeMinutesField; Layout.preferredWidth: 100
                            placeholderText: qsTranslate("PlannerPanel", "Minutes"); validator: IntValidator { bottom: 1 }
                            color: root.plannerStyle.text
                        }
                        PlannerField { id: timeNoteField; Layout.fillWidth: true; placeholderText: qsTranslate("PlannerPanel", "Entry note (optional)"); color: root.plannerStyle.text }
                        PlannerButton { text: qsTranslate("PlannerPanel", "Record"); onClicked: { if (plannerController.addTimeEntry(root.taskState.detail.taskId, timeMinutesField.text, timeNoteField.text)) { timeMinutesField.clear(); timeNoteField.clear(); root.refreshDetails(root.taskState.detail.taskId) } detailsMessage.text = plannerController.error } }
                    }
                    Text { font.family: root.plannerStyle.fontFamily; id: detailsMessage; visible: text.length > 0; text: ""; color: root.plannerStyle.error; font.pixelSize: 9; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                    Rectangle { Layout.fillWidth: true; height: 1; color: root.plannerStyle.border }
                    Text { font.family: root.plannerStyle.fontFamily; visible: (root.taskState.detail.sourceType || "local") !== "local"; text: qsTranslate("PlannerPanel", "Import source"); color: root.plannerStyle.accent; font.pixelSize: 12; font.weight: Font.DemiBold }
                    Text {
                        font.family: root.plannerStyle.fontFamily
                        visible: (root.taskState.detail.sourceType || "local") !== "local"
                        text: qsTranslate("PlannerPanel", "Imported from %1 · profile %2 · source task %3 · revision %4 · created %5 · updated %6 · imported %7")
                            .arg(root.taskState.detail.sourceType || "").arg(root.taskState.detail.sourceProfileIdentity || "—").arg(root.taskState.detail.sourceTaskId || "—")
                            .arg(root.taskState.detail.sourceRevision || "—").arg(root.taskState.detail.sourceCreatedAt || "—").arg(root.taskState.detail.sourceUpdatedAt || "—").arg(root.taskState.detail.importedAt || "—")
                        color: root.plannerStyle.muted; font.pixelSize: 9; wrapMode: Text.WordWrap; Layout.fillWidth: true
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PlannerButton { text: qsTranslate("PlannerPanel", "Delete"); onClicked: root.requestDelete(root.taskState.detail.taskId) }
                PlannerButton { text: qsTranslate("PlannerPanel", "Edit"); onClicked: root.editFromDetails() }
            }
        }
    }
    PlannerDialog {
        id: notePicker; modal: true; title: qsTranslate("PlannerPanel", "Link Existing Note"); standardButtons: Dialog.Close
        preferredWidth: 560; preferredHeight: 540
        contentItem: ColumnLayout {
            spacing: 8
            PlannerField { id: noteSearchField; Layout.fillWidth: true; placeholderText: qsTranslate("PlannerPanel", "Search note titles, folders, or tags"); onTextChanged: root.refreshNoteCandidates() }
            ListView {
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 4
                model: root.noteCandidates
                delegate: Rectangle {
                    required property var modelData
                    width: ListView.view.width; height: 58; color: root.plannerStyle.surface; border.color: root.plannerStyle.border
                    RowLayout {
                        anchors.fill: parent; anchors.margins: 7; spacing: 8
                        Text { font.family: root.plannerStyle.fontFamily; text: "▧"; color: root.plannerStyle.info; font.pixelSize: 14 }
                        ColumnLayout {
                            Layout.fillWidth: true; spacing: 1
                            Text { font.family: root.plannerStyle.fontFamily; text: modelData.title; color: root.plannerStyle.text; font.pixelSize: 10; elide: Text.ElideRight; Layout.fillWidth: true }
                            Text { font.family: root.plannerStyle.fontFamily; text: modelData.folderPath || ((modelData.tags || []).length ? (modelData.tags || []).join(", ") : qsTranslate("PlannerPanel", "Workspace Notes")); color: root.plannerStyle.muted; font.pixelSize: 9; elide: Text.ElideMiddle; Layout.fillWidth: true }
                        }
                        Text { visible: !!modelData.alreadyLinked; text: qsTranslate("PlannerPanel", "Already linked"); color: root.plannerStyle.muted; font.family: root.plannerStyle.fontFamily; font.pixelSize: 9 }
                        PlannerButton { visible: !modelData.alreadyLinked; enabled: !!plannerController.hasWorkspace; text: qsTranslate("PlannerPanel", "Link"); Accessible.name: qsTranslate("PlannerPanel", "Link note %1").arg(modelData.title); onClicked: root.linkPickerNote(modelData.noteId) }
                    }
                }
            }
            Text { visible: root.noteCandidates.length === 0; text: qsTranslate("PlannerPanel", "No available notes match this search."); color: root.plannerStyle.muted; font.family: root.plannerStyle.fontFamily; font.pixelSize: 10 }
            Text { id: notePickerMessage; visible: text.length > 0; text: ""; color: root.noteCandidates.length > 0 ? root.plannerStyle.info : root.plannerStyle.error; font.family: root.plannerStyle.fontFamily; font.pixelSize: 9; wrapMode: Text.WordWrap; Layout.fillWidth: true }
        }
    }
    Connections {
        target: plannerController
        ignoreUnknownSignals: true
        function onTaskNoteLinksChanged(workspaceId, taskId, noteId) {
            if (root.taskState.detail.taskId === taskId && detailsDialog.visible)
                root.refreshDetails(taskId)
        }
        function onWorkspaceNoteMetadataChanged(workspaceId) {
            if (workspaceId === plannerController.workspaceId && root.taskState.detail.taskId && detailsDialog.visible)
                root.refreshDetails(root.taskState.detail.taskId)
        }
        function onActivityChanged(taskId) {
            if (root.taskState.detail.taskId === taskId && detailsDialog.visible) root.refreshActivity()
        }
    }
    PlannerDialog {
        id: deleteDialog; modal: true; title: qsTranslate("PlannerPanel", "Delete task?"); standardButtons: Dialog.Yes | Dialog.Cancel
        preferredWidth: 380
        contentItem: Text { font.family: root.plannerStyle.fontFamily; text: qsTranslate("PlannerPanel", "This permanently removes the task and its Planner details from this workspace."); color: root.plannerStyle.secondary; wrapMode: Text.WordWrap }
        onAccepted: root.confirmDelete()
    }
}
