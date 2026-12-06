import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root
    objectName: "workspacePlannerPanel"
    color: "transparent"
    implicitWidth: 520
    implicitHeight: plannerContent.implicitHeight
    readonly property string fontFamily: typeof themeController.fontFamily === "string"
                                         ? themeController.fontFamily : "Cascadia Code"
    readonly property color onAccent: typeof themeController.background !== "undefined"
                                      ? themeController.background : "#080F24"
    property color accent: themeController.accent
    property color accentHover: themeController.accentHover
    property color surface: themeController.raisedSurface
    property color panel: themeController.panelSurface
    property color border: themeController.borderSubtle
    property color borderStrong: themeController.borderStrong
    property color hoverSurface: themeController.hoverSurface
    property color activeSurface: themeController.activeSurface
    property color text: themeController.textPrimary
    property color secondary: themeController.textSecondary
    property color muted: themeController.textMuted
    property color success: themeController.success
    property color warning: themeController.warning
    property color error: themeController.error
    property color info: themeController.info
    property var statusKeys: ["backlog", "todo", "in_progress", "in_review", "done"]
    property var statusLabels: [qsTr("Backlog"), qsTr("To Do"), qsTr("In Progress"), qsTr("In Review"), qsTr("Done")]
    property var columns: [
        { key: "backlog", title: qsTr("Backlog") },
        { key: "todo", title: qsTr("To Do") },
        { key: "in_progress", title: qsTr("In Progress") },
        { key: "in_review", title: qsTr("In Review") },
        { key: "done", title: qsTr("Done") }
    ]
    property var calendarMonth: new Date(new Date().getFullYear(), new Date().getMonth(), 1)
    readonly property var controller: plannerController
    property alias detail: sharedTaskState.detail
    property alias editorTaskId: taskEditor.editorTaskId
    property alias editorTaskRevision: taskEditor.editorTaskRevision
    property alias editorDirty: taskEditor.editorDirty
    property alias selectedDependencyId: taskEditor.selectedDependencyId
    property alias selectedDependencyIds: taskEditor.selectedDependencyIds
    property alias activityFilter: taskDetails.activityFilter
    property alias selectedGitCommitShas: taskDetails.selectedGitCommitShas
    property alias noteCandidates: taskDetails.noteCandidates
    property alias selectedTaskToDelete: taskDetails.selectedTaskToDelete
    property alias selectedMilestoneId: milestones.selectedMilestoneId
    property string knownWorkspaceId: ""
    property string sortField: "createdAt"
    property bool sortDescending: false
    property var importController: typeof plannerImportController !== "undefined" ? plannerImportController : null

    component PlannerButton: PlannerControls.PlannerButton { plannerStyle: root }
    component PlannerField: PlannerControls.PlannerField { plannerStyle: root }
    component PlannerComboBox: PlannerControls.PlannerComboBox { plannerStyle: root }
    component PlannerCheckBox: PlannerControls.PlannerCheckBox { plannerStyle: root }
    component PlannerProgressBar: PlannerControls.PlannerProgressBar { plannerStyle: root }

    QtObject {
        id: sharedTaskState
        property var detail: ({})
    }

    Component.onCompleted: root.knownWorkspaceId = plannerController.workspaceId
    Connections {
        target: plannerController
        function onCreateTaskRequested() { root.openEditor("") }
        function onFocusSearchRequested() { plannerController.setCollapsed(false); searchField.forceActiveFocus() }
        function onOpenTaskDetailsRequested(taskId) { root.openDetails(taskId) }
        function onActionRunsChanged(taskId) { if (root.detail.taskId === taskId) root.refreshDetails(taskId) }
        function onChanged() {
            if (root.knownWorkspaceId === plannerController.workspaceId) return
            root.knownWorkspaceId = plannerController.workspaceId
            root.detail = ({})
            root.editorDirty = false
            root.selectedDependencyIds = []
            root.selectedMilestoneId = ""
            taskEditor.close()
            taskDetails.closeDetails()
            milestones.close()
            taskDetails.closeDeleteConfirmation()
        }
    }

    function isoDate(date) {
        return date.getFullYear().toString().padStart(4, "0") + "-" + (date.getMonth() + 1).toString().padStart(2, "0") + "-" + date.getDate().toString().padStart(2, "0")
    }
    function calendarCellDate(cellIndex) {
        var first = new Date(calendarMonth.getFullYear(), calendarMonth.getMonth(), 1)
        var mondayOffset = (first.getDay() + 6) % 7
        return new Date(first.getFullYear(), first.getMonth(), 1 - mondayOffset + cellIndex)
    }
    function calendarTitle() { return calendarMonth.toLocaleDateString(Qt.locale(), "MMMM yyyy") }
    function openEditor(taskId) { taskEditor.openEditor(taskId) }
    function requestEditorClose() { taskEditor.requestEditorClose() }
    function saveEditor() { taskEditor.saveEditor() }
    function openDetails(taskId) { taskDetails.openDetails(taskId) }
    function refreshDetails(taskId) { taskDetails.refreshDetails(taskId) }

    ColumnLayout {
        id: plannerContent
        anchors.fill: parent
        spacing: 10

        Rectangle {
            id: plannerHeader
            objectName: "plannerHeader"
            Layout.fillWidth: true
            radius: 0
            color: root.panel
            border.color: root.border
            implicitHeight: headerLayout.implicitHeight + 28
            GridLayout {
                id: headerLayout
                anchors.fill: parent
                anchors.margins: 14
                columns: root.width >= 1000 || plannerController.collapsed ? 2 : 1
                rowSpacing: 12; columnSpacing: 16
                ColumnLayout {
                    visible: !plannerController.collapsed
                    Layout.fillWidth: true
                    spacing: 4
                    RowLayout {
                        spacing: 8
                        Text { font.family: root.fontFamily; text: qsTr("Workspace Planner"); color: root.text; font.pixelSize: 17; font.weight: Font.DemiBold }
                        Rectangle {
                            radius: 0; color: root.activeSurface; border.color: root.borderStrong
                            implicitWidth: Math.min(180, contextLabel.implicitWidth) + 16; implicitHeight: 24
                            Text { font.family: root.fontFamily; id: contextLabel; anchors.centerIn: parent; text: plannerController.hasWorkspace ? plannerController.workspaceName : qsTr("No workspace"); color: root.secondary; font.pixelSize: 10; elide: Text.ElideRight; width: Math.min(180, implicitWidth) }
                        }
                    }
                    Text { font.family: root.fontFamily; text: plannerController.hasWorkspace ? qsTr("Plan and track work in this workspace") : qsTr("Select a workspace to start planning"); color: root.muted; font.pixelSize: 11 }
                    Flow {
                        Layout.fillWidth: true
                        spacing: 12
                        Repeater {
                            model: [
                                { value: plannerController.totalCount, label: qsTr("tasks"), color: root.secondary },
                                { value: plannerController.inProgressCount, label: qsTr("in progress"), color: root.info },
                                { value: plannerController.completedCount, label: qsTr("done"), color: root.success },
                                { value: plannerController.overdueCount, label: qsTr("overdue"), color: plannerController.overdueCount ? root.error : root.muted }
                            ]
                            delegate: Text { font.family: root.fontFamily; required property var modelData; text: modelData.value + " " + modelData.label; color: modelData.color; font.pixelSize: 10 }
                        }
                        Rectangle { width: 1; height: 14; color: root.border }
                        Text { font.family: root.fontFamily; text: qsTr("Next: %1").arg(plannerController.nearestDeadline); color: root.muted; font.pixelSize: 10; elide: Text.ElideRight; width: Math.min(220, implicitWidth) }
                    }
                }
                ColumnLayout {
                    visible: plannerController.collapsed
                    Layout.fillWidth: true; spacing: 5
                    RowLayout {
                        Text { font.family: root.fontFamily; text: qsTr("Workspace Planner"); color: root.text; font.pixelSize: 14; font.weight: Font.DemiBold; Layout.fillWidth: true }
                        Text { font.family: root.fontFamily; text: qsTr("%1% complete").arg(plannerController.progressPercent); color: root.success; font.pixelSize: 11 }
                    }
                    PlannerProgressBar { Layout.fillWidth: true; from: 0; to: 100; value: plannerController.progressPercent }
                    Text { font.family: root.fontFamily; text: qsTr("Next deadline: %1").arg(plannerController.nearestDeadline); color: root.muted; font.pixelSize: 10 }
                }
                Flow {
                    id: headerActions
                    objectName: "plannerHeaderActions"
                    Layout.fillWidth: true
                    Layout.preferredWidth: plannerController.collapsed ? collapseButton.implicitWidth : newTaskButton.implicitWidth + milestonesButton.implicitWidth + importButton.implicitWidth + collapseButton.implicitWidth + spacing * 3
                    Layout.maximumWidth: headerLayout.columns === 2 ? Layout.preferredWidth : Number.POSITIVE_INFINITY
                    Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                    spacing: 8
                    PlannerButton {
                        id: newTaskButton
                        objectName: "plannerNewTaskButton"
                        visible: !plannerController.collapsed
                        text: qsTr("+ New task")
                        enabled: plannerController.hasWorkspace
                        onClicked: root.openEditor("")
                        primary: true
                    }
                    PlannerButton {
                        id: milestonesButton
                        visible: !plannerController.collapsed
                        text: qsTr("Milestones")
                        objectName: "plannerMilestonesButton"
                        enabled: plannerController.hasWorkspace
                        onClicked: milestones.open()
                    }
                    PlannerButton {
                        id: importButton
                        visible: !plannerController.collapsed
                        text: qsTr("Import from SomethingQt")
                        enabled: plannerController.hasWorkspace && root.importController !== null
                        Accessible.description: qsTr("Copy tasks from a compatible SomethingQt database into a DevHub Workspace.")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Import tasks from SomethingQt")
                        onClicked: importWorkflow.open()
                    }
                    PlannerButton {
                        id: collapseButton
                        text: plannerController.collapsed ? qsTr("Expand") : qsTr("Collapse")
                        Accessible.name: text + qsTr(" Workspace Planner")
                        onClicked: plannerController.setCollapsed(!plannerController.collapsed)
                    }
                }
            }
        }

        Rectangle {
            visible: !plannerController.collapsed
            Layout.fillWidth: true
            radius: 0; color: root.panel; border.color: root.border
            implicitHeight: viewColumn.implicitHeight + 24
            ColumnLayout {
                id: viewColumn
                anchors.fill: parent; anchors.margins: 12; spacing: 10
                RowLayout {
                    Layout.fillWidth: true; spacing: 8
                    Repeater {
                        model: [qsTr("Board"), qsTr("List"), qsTr("Calendar")]
                        delegate: PlannerButton {
                            id: viewTab
                            required property int index
                            required property string modelData
                            text: modelData
                            onClicked: plannerController.setView(["board", "list", "calendar"][index])
                            background: Rectangle { radius: 0; color: plannerController.view === ["board", "list", "calendar"][index] ? (viewTab.down ? Qt.darker(root.accent, 1.2) : root.accent) : viewTab.hovered ? root.hoverSurface : "transparent"; border.width: viewTab.visualFocus ? 2 : 1; border.color: viewTab.visualFocus ? root.info : plannerController.view === ["board", "list", "calendar"][index] ? root.accent : viewTab.hovered ? root.borderStrong : "transparent" }
                            contentItem: Text { font.family: root.fontFamily; text: parent.text; color: plannerController.view === ["board", "list", "calendar"][index] ? root.onAccent : root.secondary; font.pixelSize: 11; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; leftPadding: 12; rightPadding: 12 }
                        }
                    }
                    PlannerField {
                        id: searchField
                        Layout.fillWidth: true; Layout.preferredWidth: 190; Layout.minimumWidth: 100
                        placeholderText: qsTr("Search tasks…")
                        color: root.text; placeholderTextColor: root.muted
                        onTextChanged: plannerController.setSearchText(text)
                        background: Rectangle { radius: 0; color: root.surface; border.color: searchField.activeFocus ? root.info : root.borderStrong }
                    }
                }
                GridLayout {
                    Layout.fillWidth: true; rowSpacing: 6; columnSpacing: 6
                    columns: width >= 680 ? 4 : 2
                    PlannerComboBox {
                        id: statusFilter
                        Layout.fillWidth: true; Layout.preferredWidth: 126; Layout.minimumWidth: 85
                        model: [qsTr("All statuses"), qsTr("Backlog"), qsTr("To Do"), qsTr("In Progress"), qsTr("In Review"), qsTr("Done")]
                        onActivated: plannerController.setStatusFilter(index === 0 ? "" : root.statusKeys[index - 1])
                    }
                    PlannerComboBox {
                        Layout.fillWidth: true; Layout.preferredWidth: 104; Layout.minimumWidth: 85
                        model: [qsTr("All priorities"), qsTr("High"), qsTr("Medium"), qsTr("Low")]
                        onActivated: plannerController.setPriorityFilter(["", "high", "medium", "low"][index])
                    }
                    PlannerComboBox {
                        Layout.fillWidth: true; Layout.preferredWidth: 118; Layout.minimumWidth: 90
                        model: [qsTr("Any completion"), qsTr("Active"), qsTr("Completed")]
                        onActivated: plannerController.setCompletionFilter(index === 0 ? -1 : index === 1 ? 0 : 1)
                    }
                    PlannerField {
                        Layout.fillWidth: true; Layout.preferredWidth: 118; Layout.minimumWidth: 90
                        placeholderText: qsTr("Filter tag")
                        color: root.text; placeholderTextColor: root.muted
                        onTextChanged: plannerController.setTagFilter(text)
                        background: Rectangle { radius: 0; color: root.surface; border.color: root.border }
                    }
                }
                GridLayout {
                    Layout.fillWidth: true; rowSpacing: 6; columnSpacing: 6
                    columns: width >= 860 ? 5 : width >= 540 ? 3 : 2
                    PlannerComboBox {
                        Layout.fillWidth: true; Layout.minimumWidth: 82
                        model: [{ id: "", title: qsTr("All milestones") }].concat(plannerController.milestones)
                        textRole: "title"; valueRole: "id"
                        currentIndex: { for (var mi = 0; mi < model.length; ++mi) if (model[mi].id === plannerController.milestoneFilter) return mi; return 0 }
                        onActivated: plannerController.setMilestoneFilter(currentValue || "")
                    }
                    PlannerComboBox {
                        Layout.fillWidth: true; Layout.minimumWidth: 82
                        model: [{ name: "", displayName: qsTr("All branches") }].concat(plannerController.branchOptions)
                        textRole: "displayName"; valueRole: "name"
                        currentIndex: { for (var bi = 0; bi < model.length; ++bi) if (model[bi].name === plannerController.gitBranchFilter) return bi; return 0 }
                        onActivated: plannerController.setGitBranchFilter(currentValue || "")
                    }
                    PlannerComboBox {
                        Layout.fillWidth: true; Layout.minimumWidth: 82
                        model: [qsTr("Any blocked state"), qsTr("Blocked"), qsTr("Not blocked")]
                        currentIndex: plannerController.blockedFilter < 0 ? 0 : plannerController.blockedFilter === 1 ? 1 : 2
                        onActivated: plannerController.setBlockedFilter(index === 0 ? -1 : index === 1 ? 1 : 0)
                    }
                    PlannerComboBox {
                        Layout.fillWidth: true; Layout.minimumWidth: 82
                        model: [qsTr("Any due date"), qsTr("Overdue"), qsTr("Not overdue")]
                        currentIndex: plannerController.overdueFilter < 0 ? 0 : plannerController.overdueFilter === 1 ? 1 : 2
                        onActivated: plannerController.setOverdueFilter(index === 0 ? -1 : index === 1 ? 1 : 0)
                    }
                    PlannerComboBox {
                        Layout.fillWidth: true; Layout.minimumWidth: 82
                        model: [qsTr("Any origin"), qsTr("Local"), qsTr("SomethingQt")]
                        currentIndex: Math.max(0, ["", "local", "somethingqt"].indexOf(plannerController.originFilter))
                        onActivated: plannerController.setOriginFilter(["", "local", "somethingqt"][index])
                    }
                }
                Text { font.family: root.fontFamily; visible: plannerController.branchStatus.length > 0; Layout.fillWidth: true; text: plannerController.branchStatus; color: root.muted; font.pixelSize: 9; elide: Text.ElideRight }
                Text { font.family: root.fontFamily; visible: plannerController.error.length > 0; Layout.fillWidth: true; text: plannerController.error; color: root.error; font.pixelSize: 11; wrapMode: Text.WordWrap }
                Text {
                    font.family: root.fontFamily
                    visible: !plannerController.hasWorkspace
                    Layout.fillWidth: true; Layout.preferredHeight: 58
                    text: qsTr("Choose a workspace from the sidebar to view and manage its tasks. Planner data is stored separately for each workspace.")
                    color: root.muted; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                Text {
                    font.family: root.fontFamily
                    visible: plannerController.hasWorkspace && !plannerController.loading && plannerController.totalCount === 0
                    Layout.fillWidth: true; Layout.preferredHeight: 42
                    text: qsTr("No tasks yet. Create a task to start planning this workspace.")
                    color: root.muted; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }

                Item {
                    visible: plannerController.hasWorkspace && plannerController.view === "board" && plannerController.totalCount > 0
                    Layout.fillWidth: true; Layout.preferredHeight: 350
                    Flickable {
                        anchors.fill: parent; clip: true
                        contentWidth: boardColumns.implicitWidth; contentHeight: height
                        flickableDirection: Flickable.HorizontalFlick
                        ScrollBar.horizontal: ScrollBar { policy: ScrollBar.AsNeeded }
                        RowLayout {
                            id: boardColumns
                            height: parent.height; spacing: 10
                            Repeater {
                                model: root.columns
                                delegate: Rectangle {
                                    required property var modelData
                                    Layout.preferredWidth: Math.max(210, Math.min(260, (root.width - 48) / 3))
                                    Layout.fillHeight: true
                                    radius: 0; color: root.surface; border.color: root.border
                                    ColumnLayout {
                                        anchors.fill: parent; anchors.margins: 8; spacing: 7
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Text { font.family: root.fontFamily; text: modelData.title; color: root.text; font.pixelSize: 11; font.weight: Font.DemiBold; Layout.fillWidth: true }
                                            Text { font.family: root.fontFamily; text: plannerController.statusCount(modelData.key); color: root.muted; font.pixelSize: 10 }
                                            PlannerButton { compact: true; text: "+"; enabled: plannerController.hasWorkspace; Accessible.name: qsTr("Add task to %1").arg(modelData.title); onClicked: { root.openEditor(""); taskEditor.setStatusIndex(root.statusKeys.indexOf(modelData.key)) } }
                                        }
                                        ListView {
                                            Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 7
                                            model: plannerController.boardModel(modelData.key)
                                            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                                            delegate: Rectangle {
                                                required property string taskId
                                                required property string title
                                                required property string priority
                                                required property string dueDate
                                                required property string status
                                                required property string gitBranch
                                                required property var tags
                                                required property int subtaskCount
                                                required property int completedSubtaskCount
                                                required property bool overdue
                                                required property bool blocked
                                                width: ListView.view.width; implicitHeight: cardContent.implicitHeight + 16
                                                radius: 0; color: root.panel; border.color: overdue ? root.error : root.border
                                                ColumnLayout {
                                                    id: cardContent
                                                    anchors.fill: parent; anchors.margins: 8; spacing: 5
                                                    RowLayout {
                                                        Layout.fillWidth: true
                                                        Text { font.family: root.fontFamily; text: title; color: root.text; font.pixelSize: 11; font.weight: Font.DemiBold; wrapMode: Text.WordWrap; Layout.fillWidth: true; MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.openDetails(taskId) } }
                                                        Text { font.family: root.fontFamily; text: priority.toUpperCase(); color: priority === "high" ? root.error : priority === "low" ? root.muted : root.warning; font.pixelSize: 8; font.weight: Font.DemiBold }
                                                        PlannerButton { compact: true; text: "⋯"; Accessible.name: qsTr("Task details for %1").arg(title); onClicked: root.openDetails(taskId); Layout.preferredWidth: 28 }
                                                    }
                                                    Text { font.family: root.fontFamily; visible: blocked; text: qsTr("BLOCKED"); color: root.warning; font.pixelSize: 8; font.weight: Font.DemiBold }
                                                    RowLayout {
                                                        visible: dueDate.length > 0 || subtaskCount > 0
                                                        Text { font.family: root.fontFamily; visible: dueDate.length > 0; text: qsTr("Due %1").arg(dueDate); color: overdue ? root.error : root.muted; font.pixelSize: 9; Layout.fillWidth: true }
                                                        Text { font.family: root.fontFamily; visible: subtaskCount > 0; text: qsTr("%1/%2 subtasks").arg(completedSubtaskCount).arg(subtaskCount); color: root.muted; font.pixelSize: 9 }
                                                    }
                                                    Flow {
                                                        Layout.fillWidth: true; spacing: 4
                                                        Repeater { model: tags; delegate: Rectangle { required property string modelData; radius: 0; color: root.activeSurface; implicitWidth: tagText.implicitWidth + 12; implicitHeight: 19; Text { font.family: root.fontFamily; id: tagText; anchors.centerIn: parent; text: modelData; color: root.secondary; font.pixelSize: 8 } } }
                                                    }
                                                    Text { font.family: root.fontFamily; visible: gitBranch.length > 0; text: "⑂  " + gitBranch; color: root.info; font.pixelSize: 9; elide: Text.ElideMiddle; Layout.fillWidth: true }
                                                    RowLayout {
                                                        Layout.fillWidth: true; spacing: 2
                                                        PlannerComboBox {
                                                            Layout.fillWidth: true; Layout.preferredHeight: 28
                                                            model: root.statusLabels; currentIndex: Math.max(0, root.statusKeys.indexOf(status))
                                                            onActivated: function(statusIndex) { plannerController.moveTask(taskId, root.statusKeys[statusIndex]) }
                                                        }
                                                        PlannerButton { compact: true; text: "↑"; Accessible.name: qsTr("Move task earlier"); onClicked: plannerController.shiftTaskOrder(taskId, -1) }
                                                        PlannerButton { compact: true; text: "↓"; Accessible.name: qsTr("Move task later"); onClicked: plannerController.shiftTaskOrder(taskId, 1) }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                ColumnLayout {
                    visible: plannerController.hasWorkspace && plannerController.view === "list" && plannerController.totalCount > 0
                    Layout.fillWidth: true; spacing: 0
                    Rectangle {
                        Layout.fillWidth: true; height: 34; color: root.surface; radius: 0
                        RowLayout {
                            anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 4; spacing: 4
                            PlannerButton {
                                id: completedColumnHeader
                                objectName: "plannerListCompletedHeader"
                                text: qsTr("Done"); onClicked: root.sortBy("completed")
                                Layout.preferredWidth: Math.max(58, implicitContentWidth + leftPadding + rightPadding)
                            }
                            PlannerButton { text: qsTr("Task title"); onClicked: root.sortBy("title"); Layout.fillWidth: true }
                            PlannerButton { visible: root.width >= 720; text: qsTr("Priority"); onClicked: root.sortBy("priority"); Layout.preferredWidth: 68 }
                            PlannerButton { visible: root.width >= 720; text: qsTr("Due date"); onClicked: root.sortBy("dueDate"); Layout.preferredWidth: 80 }
                            PlannerButton { text: qsTr("Status"); onClicked: root.sortBy("status"); Layout.preferredWidth: 96 }
                            Item { Layout.preferredWidth: 64 }
                        }
                    }
                    ListView {
                        objectName: "plannerTaskList"
                        Layout.fillWidth: true; Layout.preferredHeight: 310; clip: true; spacing: 2
                        model: plannerController.listModel
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                        delegate: Rectangle {
                            required property int index
                            required property string taskId
                            required property string title
                            required property bool completed
                            required property string priority
                            required property string difficulty
                            required property string dueDate
                            required property string status
                            required property string gitBranch
                            required property var tags
                            required property int subtaskCount
                            required property bool overdue
                            required property bool blocked
                            width: ListView.view.width; height: Math.max(58, listTaskContent.implicitHeight + 12)
                            color: index % 2 ? root.panel : root.surface; radius: 0
                            RowLayout {
                                id: listTaskContent
                                anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 4; spacing: 4
                                PlannerCheckBox { checked: completed; Accessible.name: qsTr("Mark %1 complete").arg(title); onClicked: plannerController.setTaskCompleted(taskId, checked); Layout.preferredWidth: completedColumnHeader.Layout.preferredWidth }
                                ColumnLayout {
                                    Layout.fillWidth: true; spacing: 1
                                    Text { font.family: root.fontFamily; text: title; color: completed ? root.secondary : root.text; font.pixelSize: 12; elide: Text.ElideRight; Layout.fillWidth: true; MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.openDetails(taskId) } }
                                    Text {
                                        font.family: root.fontFamily
                                        visible: root.width < 720
                                        text: qsTr("%1 priority · %2 · due %3").arg(priority).arg(difficulty.length ? difficulty : qsTr("not set")).arg(dueDate.length ? dueDate : qsTr("no date"))
                                        color: overdue ? root.error : root.muted; font.pixelSize: 10; elide: Text.ElideRight; Layout.fillWidth: true
                                    }
                                    Text {
                                        font.family: root.fontFamily
                                        text: qsTr("%1 · %2 · %3").arg(subtaskCount ? qsTr("%1 subtasks").arg(subtaskCount) : qsTr("No subtasks")).arg(tags.length ? tags.join(", ") : qsTr("No tags")).arg(gitBranch.length ? gitBranch : qsTr("No branch"))
                                        color: root.muted; font.pixelSize: 10; elide: Text.ElideRight; Layout.fillWidth: true
                                    }
                                    Text { font.family: root.fontFamily; visible: blocked; text: qsTr("Blocked"); color: root.warning; font.pixelSize: 10 }
                                }
                                Text { font.family: root.fontFamily; visible: root.width >= 720; text: priority; color: priority === "high" ? root.error : priority === "low" ? root.muted : root.warning; font.pixelSize: 11; Layout.preferredWidth: 68 }
                                Text { font.family: root.fontFamily; visible: root.width >= 720; text: dueDate.length ? dueDate : "—"; color: overdue ? root.error : root.secondary; font.pixelSize: 11; Layout.preferredWidth: 80 }
                                PlannerComboBox { Layout.preferredWidth: 96; Layout.preferredHeight: 30; model: root.statusLabels; currentIndex: Math.max(0, root.statusKeys.indexOf(status)); onActivated: function(statusIndex) { plannerController.moveTask(taskId, root.statusKeys[statusIndex]) } }
                                PlannerButton { compact: true; text: "✎"; Accessible.name: qsTr("Edit %1").arg(title); onClicked: root.openEditor(taskId); Layout.preferredWidth: 30 }
                                PlannerButton { compact: true; text: "⋯"; Accessible.name: qsTr("Task details for %1").arg(title); onClicked: root.openDetails(taskId); Layout.preferredWidth: 30 }
                            }
                        }
                    }
                }

                ColumnLayout {
                    visible: plannerController.hasWorkspace && plannerController.view === "calendar" && plannerController.totalCount > 0
                    Layout.fillWidth: true; spacing: 8
                    RowLayout {
                        Layout.fillWidth: true
                        PlannerButton { compact: true; text: "‹"; Accessible.name: qsTr("Previous month"); onClicked: root.calendarMonth = new Date(root.calendarMonth.getFullYear(), root.calendarMonth.getMonth() - 1, 1) }
                        Text { font.family: root.fontFamily; text: root.calendarTitle(); color: root.text; font.pixelSize: 13; font.weight: Font.DemiBold; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter }
                        PlannerButton { compact: true; text: qsTr("Today"); onClicked: { root.calendarMonth = new Date(new Date().getFullYear(), new Date().getMonth(), 1); plannerController.setSelectedDate(root.isoDate(new Date())) } }
                        PlannerButton { compact: true; text: "›"; Accessible.name: qsTr("Next month"); onClicked: root.calendarMonth = new Date(root.calendarMonth.getFullYear(), root.calendarMonth.getMonth() + 1, 1) }
                    }
                    GridLayout {
                        Layout.fillWidth: true; columns: 7; rowSpacing: 4; columnSpacing: 4
                        Repeater {
                            model: [qsTr("Mon"), qsTr("Tue"), qsTr("Wed"), qsTr("Thu"), qsTr("Fri"), qsTr("Sat"), qsTr("Sun")]
                            delegate: Text { font.family: root.fontFamily; required property string modelData; text: modelData; color: root.muted; font.pixelSize: 9; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true }
                        }
                        Repeater {
                            model: 42
                            delegate: Rectangle {
                                required property int index
                                property var day: root.calendarCellDate(index)
                                property string dateKey: root.isoDate(day)
                                property bool currentMonth: day.getMonth() === root.calendarMonth.getMonth()
                                property int itemCount: plannerController.countForDate(dateKey)
                                function selectDate() {
                                    plannerController.setSelectedDate(dateKey)
                                    if (!currentMonth) root.calendarMonth = new Date(day.getFullYear(), day.getMonth(), 1)
                                }
                                Layout.fillWidth: true; Layout.preferredHeight: 42
                                radius: 0; color: plannerController.selectedDate === dateKey ? root.activeSurface : root.surface
                                border.color: plannerController.selectedDate === dateKey ? root.accent : root.border
                                Column {
                                    anchors.centerIn: parent; spacing: 2
                                    Text { font.family: root.fontFamily; text: day.getDate(); color: currentMonth ? root.text : root.muted; font.pixelSize: 10; anchors.horizontalCenter: parent.horizontalCenter }
                                    Row { spacing: 2; anchors.horizontalCenter: parent.horizontalCenter; Repeater { model: Math.min(itemCount, 4); delegate: Rectangle { width: 4; height: 4; radius: 0; color: root.accent } } }
                                }
                                MouseArea { anchors.fill: parent; onClicked: parent.selectDate() }
                                Accessible.name: qsTr("%1, %2 tasks").arg(dateKey).arg(itemCount)
                                Accessible.role: Accessible.Button
                                Accessible.onPressAction: selectDate()
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Text { font.family: root.fontFamily; text: plannerController.selectedDate.length ? qsTr("Tasks due %1").arg(plannerController.selectedDate) : qsTr("Select a date"); color: root.text; font.pixelSize: 11; font.weight: Font.DemiBold; Layout.fillWidth: true }
                        PlannerCheckBox { id: showUndated; text: qsTr("Show undated tasks") }
                    }
                    ListView {
                        id: calendarList
                        visible: plannerController.selectedDate.length > 0 && !showUndated.checked
                        Layout.fillWidth: true; Layout.preferredHeight: 100; clip: true; spacing: 3
                        model: plannerController.calendarModel
                        delegate: Rectangle {
                            required property string taskId; required property string title; required property string priority; required property bool overdue
                            width: calendarList.width; height: 30; radius: 0; color: root.surface; border.color: overdue ? root.error : root.border
                            RowLayout {
                                anchors.fill: parent; anchors.leftMargin: 8; anchors.rightMargin: 5
                                Text { font.family: root.fontFamily; text: title; color: root.text; font.pixelSize: 10; Layout.fillWidth: true; elide: Text.ElideRight }
                                Text { font.family: root.fontFamily; text: priority; color: root.warning; font.pixelSize: 9 }
                                PlannerButton { compact: true; text: "⋯"; Accessible.name: qsTr("Task details for %1").arg(title); onClicked: root.openDetails(taskId) }
                                PlannerButton { compact: true; text: "✎"; onClicked: root.openEditor(taskId) }
                            }
                        }
                    }
                    Text {
                        font.family: root.fontFamily
                        visible: plannerController.selectedDate.length > 0 && !showUndated.checked && calendarList.count === 0
                        Layout.fillWidth: true; Layout.preferredHeight: 28
                        text: qsTr("No tasks due on this date."); color: root.muted; font.pixelSize: 10
                        horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                    }
                    ListView {
                        id: undatedList
                        visible: showUndated.checked
                        Layout.fillWidth: true; Layout.preferredHeight: 100; clip: true; spacing: 3
                        model: plannerController.undatedModel
                        delegate: Rectangle {
                            required property string taskId; required property string title; required property string priority
                            width: undatedList.width; height: 30; radius: 0; color: root.surface; border.color: root.border
                            RowLayout {
                                anchors.fill: parent; anchors.leftMargin: 8; anchors.rightMargin: 5
                                Text { font.family: root.fontFamily; text: title; color: root.text; font.pixelSize: 10; Layout.fillWidth: true; elide: Text.ElideRight }
                                Text { font.family: root.fontFamily; text: priority; color: root.warning; font.pixelSize: 9 }
                                PlannerButton { compact: true; text: "⋯"; Accessible.name: qsTr("Task details for %1").arg(title); onClicked: root.openDetails(taskId) }
                                PlannerButton { compact: true; text: "✎"; onClicked: root.openEditor(taskId) }
                            }
                        }
                    }
                }
            }
        }
    }

    PlannerTaskEditor {
        id: taskEditor
        plannerStyle: root
        plannerController: root.controller
        taskState: sharedTaskState
        statusKeys: root.statusKeys
        statusLabels: root.statusLabels
        milestonesOpen: milestones.opened
        onMilestonesRequested: milestones.open()
    }

    PlannerTaskDetails {
        id: taskDetails
        plannerStyle: root
        plannerController: root.controller
        taskState: sharedTaskState
        onEditRequested: taskId => root.openEditor(taskId)
    }

    PlannerMilestoneDialogs {
        id: milestones
        plannerStyle: root
        plannerController: root.controller
    }

    PlannerImportWorkflow {
        id: importWorkflow
        anchors.fill: parent
        plannerStyle: root
        importController: root.importController
    }

    function sortBy(field) {
        if (sortField === field) sortDescending = !sortDescending
        else { sortField = field; sortDescending = false }
        plannerController.sortList(field, sortDescending)
    }
}
