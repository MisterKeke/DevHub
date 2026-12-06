qt_add_executable(devhub_fake_codex helpers/fake_codex_app_server.cpp)
target_compile_definitions(devhub_fake_codex PRIVATE DEVHUB_CODEX_FIXTURE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/codex")
target_link_libraries(devhub_fake_codex PRIVATE Qt6::Core project_options project_warnings)
qt_add_executable(devhub_assistant_native_probe helpers/assistant_native_probe.cpp)
target_link_libraries(devhub_assistant_native_probe PRIVATE devhub_assistant project_warnings)
# Deliberately absent from CTest: opt-in installed-native check, no inference/auth.
qt_add_executable(devhub_assistant_shutdown_driver helpers/assistant_shutdown_driver.cpp)
target_link_libraries(devhub_assistant_shutdown_driver PRIVATE devhub_assistant project_warnings)
target_compile_definitions(devhub_assistant_shutdown_driver PRIVATE
    DEVHUB_FAKE_CODEX="$<TARGET_FILE:devhub_fake_codex>")
add_dependencies(devhub_assistant_shutdown_driver devhub_fake_codex)

qt_add_executable(devhub_assistant_protocol_tests assistant_protocol_test.cpp)
qt_add_executable(devhub_assistant_compatibility_tests assistant_compatibility_test.cpp
    assistant_compatibility_test.h
    assistant_compatibility_test_runtime_admission.cpp
    assistant_compatibility_test_schema_compatibility.cpp
)
target_link_libraries(devhub_assistant_compatibility_tests PRIVATE devhub_assistant Qt6::Test project_warnings)
add_test(NAME devhub.assistant-compatibility COMMAND devhub_assistant_compatibility_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-compatibility-tests.txt,txt"
    -o "-,txt")
set_tests_properties(devhub.assistant-compatibility PROPERTIES TIMEOUT 45
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
target_link_libraries(devhub_assistant_protocol_tests PRIVATE devhub_assistant Qt6::Test project_warnings)
add_test(NAME devhub.assistant-protocol COMMAND devhub_assistant_protocol_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-protocol-tests.txt,txt")
qt_add_executable(devhub_assistant_process_tests assistant_process_test.cpp)
target_link_libraries(devhub_assistant_process_tests PRIVATE devhub_assistant Qt6::Test project_warnings)
target_compile_definitions(devhub_assistant_process_tests PRIVATE
    DEVHUB_FAKE_CODEX="$<TARGET_FILE:devhub_fake_codex>"
    DEVHUB_SHUTDOWN_DRIVER="$<TARGET_FILE:devhub_assistant_shutdown_driver>")
add_dependencies(devhub_assistant_process_tests devhub_fake_codex devhub_assistant_shutdown_driver)
add_test(NAME devhub.assistant-process COMMAND devhub_assistant_process_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-process-tests.txt,txt")
qt_add_executable(devhub_assistant_client_tests assistant_client_test.cpp
    assistant_client_test.h
    assistant_client_test_admission.cpp
    assistant_client_test_account.cpp
    assistant_client_test_turn_protocol.cpp)
target_link_libraries(devhub_assistant_client_tests PRIVATE devhub_assistant Qt6::Test project_warnings)
add_test(NAME devhub.assistant-client COMMAND devhub_assistant_client_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-client-tests.txt,txt")
set_tests_properties(devhub.assistant-protocol devhub.assistant-process devhub.assistant-client PROPERTIES
    TIMEOUT 45
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
)
qt_add_executable(devhub_assistant_controller_tests assistant_controller_test.cpp
    assistant_controller_test.h
    assistant_controller_test_delivery.cpp
    assistant_controller_test_restore_reconnect.cpp
    assistant_controller_test_shutdown_scope.cpp
)
target_link_libraries(devhub_assistant_controller_tests PRIVATE devhub_assistant Qt6::Test project_warnings)
add_test(NAME devhub.assistant-controller COMMAND devhub_assistant_controller_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-controller-tests.txt,txt")
qt_add_executable(devhub_assistant_ui_tests assistant_ui_test.cpp
    assistant_ui_test.h
    assistant_ui_test_approvals.cpp
    assistant_ui_test_composer.cpp
    assistant_ui_test_layout_scroll.cpp

    ../src/application/commands/CommandRegistry.cpp
    ../src/application/commands/ICommandSearchProvider.cpp
    ../src/presentation/assistant/AssistantPage.cpp
    ../src/presentation/assistant/AssistantPageTranscript.cpp
    ../src/presentation/widgets/SafeMarkdownBrowser.cpp
    ../src/presentation/theme/ThemeTokens.cpp
    ../src/presentation/theme/ThemeManager.cpp
    ../src/presentation/theme/ThemePalette.cpp
    ../src/presentation/theme/ThemeProxyStyle.cpp
)
target_link_libraries(devhub_assistant_ui_tests PRIVATE devhub_assistant Qt6::Widgets Qt6::Test project_warnings)
add_test(NAME devhub.assistant-ui COMMAND devhub_assistant_ui_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-ui-tests.txt,txt")
set_tests_properties(devhub.assistant-controller devhub.assistant-ui PROPERTIES TIMEOUT 45
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
)
qt_add_executable(devhub_assistant_conversation_repository_tests
    assistant_conversation_repository_test.cpp
    ../src/domain/account/AccountId.cpp
    ../src/infrastructure/notes/NotesRepository.cpp
    ../resources/database_migrations.qrc)
target_link_libraries(devhub_assistant_conversation_repository_tests PRIVATE
    devhub_assistant devhub_database Qt6::Core Qt6::Sql Qt6::Test project_options project_warnings)
add_test(NAME devhub.assistant-conversation-repository COMMAND devhub_assistant_conversation_repository_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-conversation-repository-tests.txt,txt"
    -o "-,txt")
set_tests_properties(devhub.assistant-conversation-repository PROPERTIES
    TIMEOUT 45 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(devhub_assistant_settings_tests assistant_settings_test.cpp
    ../src/presentation/settings/SettingsWindow.cpp
    ../src/presentation/settings/AssistantSettingsPanel.cpp
    ../src/presentation/settings/GitHubSettingsPanel.cpp
    ../src/presentation/settings/GitHubDeviceFlowDialog.cpp
    ../src/presentation/theme/ThemeTokens.cpp
    ../src/presentation/theme/ThemeManager.cpp
    ../src/presentation/theme/ThemePalette.cpp
    ../src/presentation/theme/ThemeProxyStyle.cpp)
target_link_libraries(devhub_assistant_settings_tests PRIVATE devhub_assistant devhub_github Qt6::Widgets Qt6::Network Qt6::Test project_warnings)
add_test(NAME devhub.assistant-settings COMMAND devhub_assistant_settings_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-settings-tests.txt,txt")
set_tests_properties(devhub.assistant-settings PROPERTIES TIMEOUT 45
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(devhub_assistant_tools_tests assistant_tools_test.cpp
    assistant_tools_test.h
    assistant_tools_test_files_notes.cpp
    assistant_tools_test_registry_approval.cpp
)
target_link_libraries(devhub_assistant_tools_tests PRIVATE devhub_assistant Qt6::Test project_warnings)
add_test(NAME devhub.assistant-tools COMMAND devhub_assistant_tools_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-tools-tests.txt,txt")
set_tests_properties(devhub.assistant-tools PROPERTIES TIMEOUT 45
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(devhub_assistant_tool_runtime_tests assistant_tool_runtime_test.cpp
    assistant_tool_runtime_test.h
    assistant_tool_runtime_test_mutations.cpp
    assistant_tool_runtime_test_reads_inventory.cpp
    assistant_tool_runtime_test_scope.cpp
)
target_link_libraries(devhub_assistant_tool_runtime_tests PRIVATE devhub_assistant Qt6::Sql Qt6::Test project_warnings)
add_test(NAME devhub.assistant-tool-runtime COMMAND devhub_assistant_tool_runtime_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/assistant-tool-runtime-tests.txt,txt")
set_tests_properties(devhub.assistant-tool-runtime PROPERTIES TIMEOUT 180
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins;TMP=${CMAKE_CURRENT_BINARY_DIR};TEMP=${CMAKE_CURRENT_BINARY_DIR}"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(devhub_something_tasks_response_tests something_tasks_response_test.cpp)
target_link_libraries(devhub_something_tasks_response_tests PRIVATE devhub_assistant Qt6::Test project_warnings)
add_test(NAME devhub.something-tasks-response COMMAND devhub_something_tasks_response_tests)
set_tests_properties(devhub.something-tasks-response PROPERTIES TIMEOUT 30
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(devhub_something_tasks_reader_tests something_tasks_reader_test.cpp)
target_link_libraries(devhub_something_tasks_reader_tests PRIVATE devhub_assistant Qt6::Sql Qt6::Test project_warnings)
add_test(NAME devhub.something-tasks-reader COMMAND devhub_something_tasks_reader_tests
    -o "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/something-tasks-reader-tests.txt,txt")
set_tests_properties(devhub.something-tasks-reader PROPERTIES TIMEOUT 45
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;TEMP=set:${CMAKE_CURRENT_BINARY_DIR};TMP=set:${CMAKE_CURRENT_BINARY_DIR}")
