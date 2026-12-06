# Targeted architectural refactoring review — 2026-12-07

## Initial assessment

The repository already had the required presentation, application, domain,
infrastructure and shared layers, with `ApplicationBootstrapper` as the
composition root. Several of the requested responsibilities were already
separated: shell workspace/archive actions and Planner wiring; Planner Git
activity; Codex protocol codec, process, write queue, runtime profile, schema
inspection, compatibility verification and item/thread decoding; Assistant
controller persistence; Git push; notes recovery; and Build/Test workflows.

The remaining concentrated areas were `MainWindow` shell actions and workspace
coordination, the multi-entity SQL Planner implementation, linked integrations
and mutations in `PlannerController`, and pending request/protocol response
handling in `CodexClient`. The Debug `windows-dev` build passed before changes.
The initial 31-target test run passed 28 targets. `assistant-tool-runtime`,
`feature-regressions` and `planner-ui` failed in local Git repository setup.

## Phases 1–4 — changes

### Phase 1: shell coordination

Added `MainWindowQuickActions.cpp` and
`MainWindowWorkspaceCoordination.cpp`. The former groups existing quick action
delegation; the latter groups workspace list reload, selection restore, creation
and activation. `ApplicationBootstrapper` remains the only composition root.
MainWindow still owns the shell widgets, QML context properties and window
events. Existing archive handling, Planner wiring, `WorkspaceContext`, service
and build/test services are reused.

### Phase 2: Planner persistence

Kept `SqlPlannerRepository` as the public repository facade. Added
`SqlPlannerRepositoryTaskRelations.cpp` for tags, subtasks and dependencies,
`SqlPlannerRepositoryHistory.cpp` for time entries, action runs and milestones,
and `SqlPlannerRepositoryPrivate.h` for shared SQL helpers. All operations still
use the same `InternalDatabaseManager` connection and account/workspace scope.
Transaction guards, optimistic revisions, rollback, relation writes and error
mapping remain in the same operations. No migration or schema changed.

### Phase 3: Planner presentation facade

Kept the QML-facing `PlannerController` contract and its model/workspace state.
Moved Git activity, linked notes, linked service/build actions, and task,
milestone and time-entry mutations into `PlannerControllerGitActivity.cpp`,
`PlannerControllerLinkedNotes.cpp`, `PlannerControllerLinkedActions.cpp` and
`PlannerControllerMutations.cpp`. Small shared presentation helpers are in the
private `PlannerControllerPrivate.h`. Existing `PlannerGitActivityCoordinator`,
`PlannerTaskEditorPayload`, `PlannerService`, notes and activity services are
reused.

### Phase 4: Codex client

Added `CodexClientProtocol.cpp` for incoming message dispatch, request/response
correlation and response validation. Shared internal helpers moved to
`CodexClientSupport.h`. Added `CodexRequestTracker` to own pending IDs and their
operation, deadline, generation, account epoch and thread scope. It rejects
invalid/reused IDs and makes completion a take-once operation. Deadline discovery
remains event-driven and non-mutating; connection/session state, transport
admission, runtime generation and security decisions remain in `CodexClient`.
Added focused tracker coverage in `codex_request_tracker_test.cpp`.

## Phase 5 — secondary component review

| Area | Review and disposition |
| --- | --- |
| GitHub service and pull request panel | Authentication, repository resolution and monitoring already have separate files; pull request detail presentation is also separated. The remaining service methods share asynchronous request and repository state, so no further split was justified. |
| Assistant controller and tool runtime | Persistence is already in `AssistantControllerPersistence.cpp`; runtime reads and mutations already have separate handlers. The remaining controller owns turn/session state and the runtime owns scope, approval and cancellation checks, so their state was kept together. |
| Application bootstrap | The 590-line bootstrap owns ordered service construction and authenticated startup. Splitting registrations into another composition system would duplicate the existing root, so it remains centralized. |
| Git service | Read/status and typed mutation operations are grouped in `GitService.cpp`; push approval and reconciliation are already in `GitServicePush.cpp`. Argument validation and repository serialization were left intact. |
| Planner import, Notes and Build/Test | Planner import has a separate controller and streaming helper; Notes recovery and Build/Test workflows already have dedicated files. These components own UI lifecycle and asynchronous operation state and were left cohesive. |
| SomethingQt reader and Planner QML | The reader is a single read-only, transaction-scoped importer. Planner QML already separates controls, task editing/details, import and milestone dialogs from the panel facade. No transport or storage duplication was found. |

## Phase 6 — future integration readiness

Existing application operations can be composed without presentation widgets:
`WorkspaceManager`, `GitService`, `PlannerService`, the notes repository
interface, `BuildExecutionCoordinator` and `ServiceCoordinator` already own the
relevant use cases. `CommandRegistry` and `AssistantToolRuntime` reuse those
operations for the current alternate entry point. Future adapters must still
establish the signed-in account, active workspace, authorization and cancellation
scope. This change adds no MCP, IPC, HTTP, listener or second command runner.

## Phase 7 — validation

- Baseline and final Debug builds used the existing Qt 6.11 / MinGW
  `windows-dev` configuration. The final build completed successfully.
- Planner persistence, note-link and SomethingQt import targets passed after the
  SQL extraction.
- The new Codex request-tracker test passed. The final full run also passed
  Codex protocol, client, compatibility, process, controller, Assistant tool,
  Planner, migration and QML runtime targets.
- Final full CTest result: 30 of 32 targets passed. The remaining failures were
  `devhub.assistant-tool-runtime` and `devhub.feature-regressions`, both also
  failed at baseline. Their logs show Git subprocess setup failures while
  creating disposable repositories (`git init` / `git init --initial-branch`);
  both still failed in an isolated rerun. `devhub.planner-ui`, which also failed
  at baseline and in one focused rerun for `git init`, passed in the final full
  run.
- `git diff --check` passed. Tests used the existing temporary test directories;
  no production database or user data was used.

The MSVC preset, packaged runtime, manual signed-in shell flow and live Codex
integration were not run. This work did not alter Git, GitHub, Assistant tool
permissions, session isolation, database migrations, settings or user data.

## Phase 8 — final review

The public repository and QML controller contracts remain stable. No new
third-party dependency, database connection or global service locator was added.
No repeated SQL query or persistence transaction was introduced by the file
extractions. Request completion still removes pending state before callbacks,
disconnect drains pending operations before signaling closure, and stale
generation checks remain in the client. The remaining large files are cohesive:
MainWindow owns window composition and events; `SqlPlannerRepository` owns the
public task repository contract; `PlannerController` owns QML presentation state;
and `CodexClient` remains the single source of live session and connection state.

### Primary file line counts

| Production file | Before | After |
| --- | ---: | ---: |
| `MainWindow.cpp` | 1,496 | 1,274 |
| `SqlPlannerRepository.cpp` | 1,636 | 796 |
| `PlannerController.cpp` | 1,071 | 551 |
| `CodexClient.cpp` | 1,163 | 809 |
