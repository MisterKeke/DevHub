set(_devhub_qml_files
    resources/qml/Authentication.qml
    resources/qml/MainShell.qml
    resources/qml/PlannerPanel.qml
    resources/qml/PlannerImportWorkflow.qml
    resources/qml/PlannerControls.qml
    resources/qml/PlannerTaskEditor.qml
    resources/qml/PlannerTaskDetails.qml
    resources/qml/PlannerMilestoneDialogs.qml
    resources/qml/Theme.qml
    resources/qml/BrandMark.qml
    resources/qml/DarkField.qml
    resources/qml/PinkButton.qml
    resources/qml/PasswordField.qml
    resources/qml/LockMark.qml
    resources/qml/ShellButton.qml
)
foreach(_devhub_qml_file IN LISTS _devhub_qml_files)
    get_filename_component(_devhub_qml_alias "${_devhub_qml_file}" NAME)
    set_source_files_properties("${_devhub_qml_file}" PROPERTIES
        QT_RESOURCE_ALIAS "${_devhub_qml_alias}")
endforeach()
set_source_files_properties(resources/qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(devhub
    URI DevHub
    VERSION 1.0
    DEPENDENCIES QtQuick.Controls QtQuick.Layouts
    QML_FILES
        ${_devhub_qml_files}
)
qt_import_qml_plugins(devhub)

# Qt's generated QML cache code can instantiate unreachable branches in Qt
# headers under MSVC /O2. Keep /W4 and /WX for application sources and suppress
# only C4702 in the generated cache compilation units.
get_target_property(_devhub_sources devhub SOURCES)
foreach(_devhub_source IN LISTS _devhub_sources)
    if(_devhub_source MATCHES "/\\.rcc/qmlcache/.*\\.cpp$")
        set_property(SOURCE "${_devhub_source}" APPEND PROPERTY COMPILE_OPTIONS
            "$<$<CXX_COMPILER_ID:MSVC>:/wd4702>")
    endif()
endforeach()
