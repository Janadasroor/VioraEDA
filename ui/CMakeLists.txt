set(VIOUI_SOURCES ${UI_SOURCES})
list(TRANSFORM VIOUI_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/../")

# Add UI Command Server files
list(APPEND VIOUI_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/app_command_server.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/app_command_server.cpp"
)

# Add Python REPL Console files
list(APPEND VIOUI_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/python_console_widget.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/python_console_widget.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/python_executor.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/python_executor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/python_hooks.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/python_hooks.cpp"
)

# Add Waveform helper files
list(APPEND VIOUI_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/waveform_expression_parser.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/waveform_expression_parser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/waveform_math_processor.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/waveform_math_processor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/waveform_csv_helper.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/waveform_csv_helper.cpp"
)

add_library(VioUI STATIC ${VIOUI_SOURCES})
set_target_properties(VioUI PROPERTIES AUTOMOC ON)
vioraeda_configure_module_target(VioUI)
target_link_libraries(VioUI PUBLIC VioCore VioSymbols VioSimulator VioPython)

# Top-level desktop application shell (project_manager) — owns cross-module composition.
set(VIOAPPSHELL_SOURCES ${APP_SHELL_SOURCES})
list(TRANSFORM VIOAPPSHELL_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/../")
add_library(VioAppShell STATIC ${VIOAPPSHELL_SOURCES})
set_target_properties(VioAppShell PROPERTIES AUTOMOC ON)
vioraeda_configure_module_target(VioAppShell)
target_link_libraries(VioAppShell PUBLIC VioVioraIDE VioSchematic VioraPCBCore VioUI VioFootprints VioSymbols VioSimulator VioPython VioCore)
if(TARGET Qt${QT_VERSION_MAJOR}::WebSockets)
    target_link_libraries(VioUI PRIVATE Qt${QT_VERSION_MAJOR}::WebSockets)
endif()

# Enable Python embedding in UI components
if(VIOSPICE_ENABLE_PYTHON)
    target_compile_definitions(VioUI PRIVATE HAVE_PYTHON)
    target_include_directories(VioUI PRIVATE ${Python3_INCLUDE_DIRS})
    target_link_libraries(VioUI PRIVATE Python3::Python)
endif()

# Disable AUTOUIC for files without .ui files
set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/app_command_server.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/python_executor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/python_hooks.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/waveform_expression_parser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/waveform_math_processor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/waveform_csv_helper.cpp"
    PROPERTIES SKIP_AUTOUIC ON
)
