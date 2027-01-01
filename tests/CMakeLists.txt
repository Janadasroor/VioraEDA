# Root test aggregation entrypoint.
if(VIOSPICE_ENABLE_TESTS)
    # Stage the VioMATRIXC code models (.cm) where the integration tests can find
    # them: the simulator resolves model files relative to the test binary's
    # directory (build/tests/<sub>/, which walks up to build/tests/cm).
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/tests/cm")
    file(GLOB _test_cm_files "${CMAKE_BINARY_DIR}/cm/*.cm")
    if(_test_cm_files)
        file(COPY ${_test_cm_files} DESTINATION "${CMAKE_BINARY_DIR}/tests/cm")
    endif()
    unset(_test_cm_files)
    set(_VIO_TEST_DAG_LIBS
        VioAppShell
        VioVioraIDE
        VioSchematic
        VioraPCBCore
        VioFootprints
        VioSymbols
        VioUI
        VioSimulator
        VioPython
        VioCore
    )
    vioraeda_add_test(test_design_rule
        SOURCES test_design_rule.cpp test_design_rule.h
        LINK_LIBS ${_VIO_TEST_DAG_LIBS}
    )
    vioraeda_add_test(test_serialization_and_cloning
        SOURCES test_serialization_and_cloning.cpp test_serialization_and_cloning.h
        LINK_LIBS ${_VIO_TEST_DAG_LIBS}
    )
    vioraeda_add_test(test_library_performance
        SOURCES test_library_performance.cpp
        LINK_LIBS ${_VIO_TEST_DAG_LIBS}
    )
    vioraeda_add_test(test_symbol_stub_resolution
        SOURCES test_symbol_stub_resolution.cpp
        LINK_LIBS ${_VIO_TEST_DAG_LIBS}
    )
    vioraeda_add_test(test_symbol_editor_e2e
        SOURCES test_symbol_editor_e2e.cpp test_symbol_editor_e2e.h ../resources/resources.qrc
        LINK_LIBS ${_VIO_TEST_DAG_LIBS}
    )
    vioraeda_add_test(test_footprint_editor_e2e
        SOURCES test_footprint_editor_e2e.cpp test_footprint_editor_e2e.h ../resources/resources.qrc
        LINK_LIBS ${_VIO_TEST_DAG_LIBS}
    )
    if(BUILD_VIOSPICE_CLI)
        target_compile_definitions(test_footprint_editor_e2e PRIVATE VIO_CMD_PATH=\"$<TARGET_FILE:viora>\")
    endif()
    vioraeda_add_test(test_pcb_system
        SOURCES test_pcb_system.cpp test_pcb_system.h ../resources/resources.qrc
        LINK_LIBS ${_VIO_TEST_DAG_LIBS}
    )
    vioraeda_add_test(test_viora_libs_simulation
        SOURCES test_viora_libs_simulation.cpp test_viora_libs_simulation.h
        LINK_LIBS ${_VIO_TEST_DAG_LIBS}
    )
    vioraeda_add_test(unit_audit_p0_regressions
        SOURCES unit/test_audit_p0_regressions.cpp
        LINK_LIBS ${_VIO_TEST_DAG_LIBS}
    )
    set_tests_properties(unit_audit_p0_regressions PROPERTIES
        LABELS "fast;unit;regression"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
endif()

# CLI-based regression tests (no Python needed)
if(VIOSPICE_ENABLE_TESTS AND BUILD_VIOSPICE_CLI)
    add_executable(test_sim_golden
        regression/test_sim_golden.cpp
    )
    target_compile_definitions(test_sim_golden PRIVATE VIO_CMD_PATH=\"$<TARGET_FILE:viora>\")
    target_link_libraries(test_sim_golden PRIVATE Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME regression.sim_golden COMMAND test_sim_golden ${CMAKE_SOURCE_DIR}/tests/circuits)
    set_tests_properties(regression.sim_golden PROPERTIES LABELS "fast;regression;simulator")

    add_executable(test_cli_schematic_create
        regression/test_cli_schematic_create.cpp
    )
    target_compile_definitions(test_cli_schematic_create PRIVATE VIO_CMD_PATH=\"$<TARGET_FILE:viora>\")
    target_link_libraries(test_cli_schematic_create PRIVATE Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME regression.cli_schematic_create COMMAND test_cli_schematic_create)
    set_tests_properties(regression.cli_schematic_create PROPERTIES LABELS "fast;regression;cli")

    # Production validation suite — auto-discovers 200 test circuits
    add_executable(test_production_validation
        regression/test_production_validation.cpp
    )
    target_compile_definitions(test_production_validation PRIVATE VIO_CMD_PATH=\"$<TARGET_FILE:viora>\")
    target_link_libraries(test_production_validation PRIVATE Qt${QT_VERSION_MAJOR}::Core)
    add_test(NAME regression.production_validation
        COMMAND test_production_validation ${CMAKE_SOURCE_DIR}/tests/production_validation
    )
    set_tests_properties(regression.production_validation PROPERTIES
        LABELS "slow;regression;simulator"
        TIMEOUT 600
    )
endif()

# C++ unit, integration, and regression test suites (do not require Python)
if(VIOSPICE_ENABLE_TESTS)
    add_subdirectory(unit/ux)
    add_subdirectory(unit/parser)
    add_subdirectory(integration)
    add_subdirectory(regression)
endif()
# add_subdirectory(benchmarks)
