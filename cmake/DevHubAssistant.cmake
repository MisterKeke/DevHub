set(DEVHUB_ASSISTANT_SOURCES
    src/application/assistant/ICodexExecutableProbe.h
    src/application/assistant/ICodexClient.h
    src/application/assistant/IConversationRepository.h
    src/infrastructure/assistant/SqlConversationRepository.h
    src/infrastructure/assistant/SqlConversationRepository.cpp
    src/application/assistant/AssistantController.h
    src/application/assistant/AssistantController.cpp
    src/application/assistant/AssistantControllerPersistence.cpp
    src/application/assistant/AssistantTypes.h
    src/application/assistant/CodexCompatibility.h
    src/application/assistant/AssistantToolRegistry.h
    src/application/assistant/AssistantToolRegistry.cpp
    src/application/assistant/AssistantToolHandlers.h
    src/application/assistant/AssistantToolHandlers.cpp
    src/application/assistant/AssistantToolRuntime.h
    src/application/assistant/AssistantToolRuntime.cpp
    src/application/assistant/AssistantToolRuntimeMutations.cpp
    src/application/assistant/AssistantToolRuntimeReadHandlers.cpp
    src/application/assistant/AssistantToolRuntimeHelpers.h
    src/application/assistant/SomethingTasksResponse.h
    src/application/assistant/SomethingTasksResponse.cpp
    src/infrastructure/assistant/SomethingTasksReader.h
    src/infrastructure/assistant/SomethingTasksReader.cpp
    src/application/assistant/AssistantApprovalCoordinator.h
    src/application/assistant/AssistantApprovalCoordinator.cpp
    src/application/assistant/ICodexTransport.h
    src/infrastructure/codex/CodexExecutableLocator.h
    src/infrastructure/codex/CodexExecutableLocator.cpp
    src/infrastructure/codex/CodexVersionSupport.h
    src/infrastructure/codex/CodexVersionSupport.cpp
    src/infrastructure/codex/CodexProtocolCodec.h
    src/infrastructure/codex/CodexProtocolCodec.cpp
    src/infrastructure/codex/CodexWriteQueue.h
    src/infrastructure/codex/CodexWriteQueue.cpp
    src/infrastructure/codex/CodexProcess.h
    src/infrastructure/codex/CodexProcess.cpp
    src/infrastructure/codex/CodexClient.h
    src/infrastructure/codex/CodexClient.cpp
    src/infrastructure/codex/CodexClientSupport.h
    src/infrastructure/codex/CodexClientDecoding.cpp
    src/infrastructure/codex/CodexClientProtocol.cpp
    src/infrastructure/codex/CodexRequestTracker.h
    src/infrastructure/codex/CodexRequestTracker.cpp
    src/infrastructure/codex/CodexRuntimeProfile.h
    src/infrastructure/codex/CodexRuntimeProfile.cpp
    src/infrastructure/codex/CodexWireContract.h
    src/infrastructure/codex/CodexWireContract.cpp
    src/infrastructure/codex/CodexProtocolProfile.h
    src/infrastructure/codex/CodexProtocolProfile.cpp
    src/infrastructure/codex/CodexSchemaSurface.h
    src/infrastructure/codex/CodexSchemaSurface.cpp
    src/infrastructure/codex/CodexSchemaInspector.h
    src/infrastructure/codex/CodexSchemaInspector.cpp
    src/infrastructure/codex/CodexBehaviorVerifier.h
    src/infrastructure/codex/CodexBehaviorVerifier.cpp
    src/infrastructure/codex/CodexProcessTree.h
    src/infrastructure/codex/CodexProcessTree.cpp
    src/application/git/GitExecutableLocator.cpp
    src/application/git/GitCommandRunner.cpp
    src/application/git/GitStatusParser.cpp
    src/application/git/GitRepositoryLocator.cpp
    src/application/git/GitService.cpp
    src/application/git/GitServicePush.cpp
    src/application/git/GitServicePrivate.h
    resources/codex_contracts.qrc
    resources/codex_verification.qrc
)

function(configure_devhub_assistant target)
    target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(${target} PUBLIC project_options devhub_core devhub_settings devhub_file_services devhub_services devhub_workspaces Qt6::Core
        PRIVATE project_warnings devhub_database Qt6::Sql)
endfunction()

add_library(devhub_assistant STATIC ${DEVHUB_ASSISTANT_SOURCES})
configure_devhub_assistant(devhub_assistant)

if(DEVHUB_BUILD_LIVE_ASSISTANT_TESTS)
    # Keep the development inference-validation policy out of the production
    # library and app even when the dedicated opt-in test target is enabled.
    add_library(devhub_assistant_live_validation STATIC ${DEVHUB_ASSISTANT_SOURCES})
    configure_devhub_assistant(devhub_assistant_live_validation)
    target_compile_definitions(devhub_assistant_live_validation PRIVATE
        DEVHUB_ASSISTANT_LIVE_VALIDATION_BUILD=1)
endif()
