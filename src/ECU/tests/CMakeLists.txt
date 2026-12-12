# Helper: create a test executable linked against ecu_mock
function(add_ecu_test NAME)
    add_executable(${NAME} ${NAME}.cpp)
    target_link_libraries(${NAME} PRIVATE ecu_mock)
    add_test(NAME ${NAME} COMMAND ${NAME})
endfunction()

# The same for a suite of the VP37 module, owned by src/common/vp37/tests.
function(add_vp37_test NAME)
    add_executable(${NAME} ${VP37_SOURCE_DIR}/tests/${NAME}.cpp ${ARGN})
    target_link_libraries(${NAME} PRIVATE ecu_mock)
    add_test(NAME ${NAME} COMMAND ${NAME})
endfunction()

add_ecu_test(test_glowPlugs)
add_ecu_test(test_ecu_params)
add_ecu_test(test_ecuPersistence)
add_executable(test_ecu_persistence_control test_ecu_persistence_control.c
    ../../common/tests/hal_mock_c_bridge.cpp)
target_link_libraries(test_ecu_persistence_control PRIVATE ecu_mock)
if(UNIX AND NOT APPLE AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_definitions(test_ecu_persistence_control PRIVATE ECU_TEST_PARK=1)
    target_link_options(test_ecu_persistence_control PRIVATE
        "-Wl,--wrap=vp37AdapterWhileParked" "-Wl,--wrap=hal_kv_commit_ex")
endif()
add_test(NAME test_ecu_persistence_control COMMAND test_ecu_persistence_control)
add_ecu_test(test_rtcTime)
add_ecu_test(test_sc_protocol)
fiesta_add_sc_session_test_support(test_sc_protocol)
add_ecu_test(test_sc_command_handlers)
add_ecu_test(test_engineFan)
add_ecu_test(test_engineHeater)
add_ecu_test(test_engine_operation)
add_ecu_test(test_heatedWindshield)
add_ecu_test(test_sensors_calc)
add_ecu_test(test_obd2)
add_ecu_test(test_can)
add_ecu_test(test_hal_wrappers)
add_ecu_test(test_engineFuel)
add_ecu_test(test_dtcManager)
add_ecu_test(test_dtc_recovery)
add_ecu_test(test_obd_dtc_catalog)
add_ecu_test(test_turbo)
add_ecu_test(test_engine_maps)
add_vp37_test(test_adjustometer)
add_vp37_test(test_vp37)
add_vp37_test(test_vp37_current)
add_vp37_test(test_vp37_current_control)
add_ecu_test(test_vp37_adapter)
add_executable(test_vp37_current_fast ${VP37_SOURCE_DIR}/tests/test_vp37_current.cpp
    ${VP37_SOURCE_DIR}/vp37_current.c)
target_compile_definitions(test_vp37_current_fast PRIVATE VP37_PWM_FREQUENCY_HZ=1000)
target_link_libraries(test_vp37_current_fast PRIVATE ecu_mock)
add_test(NAME test_vp37_current_fast COMMAND test_vp37_current_fast)
add_executable(test_vp37_current_200hz ${VP37_SOURCE_DIR}/tests/test_vp37_current.cpp
    ${VP37_SOURCE_DIR}/vp37_current.c)
target_compile_definitions(test_vp37_current_200hz PRIVATE VP37_PWM_FREQUENCY_HZ=200)
target_link_libraries(test_vp37_current_200hz PRIVATE ecu_mock)
add_test(NAME test_vp37_current_200hz COMMAND test_vp37_current_200hz)
# The host library is built without functional tests, which is how the ECU
# ships. These two binaries compile the same sources with the tests enabled:
# one repeats the VP37 suite against the fixtures, the other covers the
# registry, the sequencer and the console parser.
# Every unit of the VP37 module, so the fixture binaries never mix units
# built with the functional tests with archive members built without.
set(ECU_VP37_SOURCES ${VP37_SOURCES})
list(REMOVE_ITEM ECU_VP37_SOURCES
    ${VP37_SOURCE_DIR}/vp37_current.c ${VP37_SOURCE_DIR}/vp37_maps.c)
set(ECU_TEST_FIXTURE_SOURCES ${ECU_VP37_SOURCES} ../tests.c ../tests_workers.c
    ../tests_helpers.c ${TEST_RUNNER_SOURCES})
# The tests-layer cases need the real test layer; the plain binary runs the
# adapter cases against the stubs.
add_executable(test_vp37_adapter_bench test_vp37_adapter.cpp
    ${ECU_TEST_FIXTURE_SOURCES})
target_compile_definitions(test_vp37_adapter_bench
    PRIVATE ECU_FUNCTIONAL_TESTS_ENABLED=1)
target_link_libraries(test_vp37_adapter_bench PRIVATE ecu_mock)
add_test(NAME test_vp37_adapter_bench COMMAND test_vp37_adapter_bench)
add_executable(test_vp37_bench ${VP37_SOURCE_DIR}/tests/test_vp37.cpp
    ${ECU_VP37_SOURCES})
target_compile_definitions(test_vp37_bench PRIVATE ECU_FUNCTIONAL_TESTS_ENABLED=1)
target_link_libraries(test_vp37_bench PRIVATE ecu_mock)
add_test(NAME test_vp37_bench COMMAND test_vp37_bench)
foreach(fuel_variant IN ITEMS normal bench)
    add_executable(test_fuel_temperature_${fuel_variant}
        ${VP37_SOURCE_DIR}/tests/test_fuel_temperature.c
        ../../common/tests/hal_mock_c_bridge.cpp)
    if(fuel_variant STREQUAL "bench")
        target_sources(test_fuel_temperature_${fuel_variant} PRIVATE ${ECU_VP37_SOURCES})
        target_compile_definitions(test_fuel_temperature_${fuel_variant} PRIVATE
            ECU_FUNCTIONAL_TESTS_ENABLED=1)
    endif()
    target_link_libraries(test_fuel_temperature_${fuel_variant} PRIVATE ecu_mock)
    add_test(NAME test_fuel_temperature_${fuel_variant}
        COMMAND test_fuel_temperature_${fuel_variant})
endforeach()
# The signed position axis and the calibration reference.
add_executable(test_vp37_position_axis
    ${VP37_SOURCE_DIR}/tests/test_vp37_position_axis.c
    ../../common/tests/hal_mock_c_bridge.cpp ${ECU_VP37_SOURCES})
target_compile_definitions(test_vp37_position_axis
    PRIVATE ECU_FUNCTIONAL_TESTS_ENABLED=1)
target_link_libraries(test_vp37_position_axis PRIVATE ecu_mock)
add_test(NAME test_vp37_position_axis COMMAND test_vp37_position_axis)
# The snapshot with its telemetry part, copied while another thread publishes.
add_executable(test_vp37_snapshot
    ${VP37_SOURCE_DIR}/tests/test_vp37_snapshot.cpp ${ECU_VP37_SOURCES})
target_compile_definitions(test_vp37_snapshot PRIVATE ECU_FUNCTIONAL_TESTS_ENABLED=1)
target_link_libraries(test_vp37_snapshot PRIVATE ecu_mock)
add_test(NAME test_vp37_snapshot COMMAND test_vp37_snapshot)
# Publications from inside the reader's poll delay make the wait deterministic.
if(UNIX AND NOT APPLE AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_executable(test_vp37_parked_flash test_vp37_parked_flash.c
        ../../common/tests/hal_mock_c_bridge.cpp)
    target_link_libraries(test_vp37_parked_flash PRIVATE ecu_mock)
    target_link_options(test_vp37_parked_flash PRIVATE "-Wl,--wrap=hal_delay_us"
        "-Wl,--wrap=hal_i2c_write_byte_bus_ex" "-Wl,--wrap=hal_i2c_read_byte_bus_ex")
    add_test(NAME test_vp37_parked_flash COMMAND test_vp37_parked_flash)
    target_compile_definitions(test_vp37_snapshot PRIVATE VP37_TEST_DELAY_HOOK=1)
    target_link_options(test_vp37_snapshot PRIVATE "-Wl,--wrap=hal_delay_us")
    # The same tests under ThreadSanitizer: the cores share the publication
    # only through atomics, so any plain access to it is reported as a race.
    # GCC's TSan runtime needs a fixed address layout on kernels with wide
    # mmap randomization, hence setarch -R. Valgrind skips the label.
    find_program(ECU_SETARCH setarch)
    # The GCC TSan runtime supports 39-, 42- and 48-bit address spaces and
    # aborts elsewhere ("unsupported VMA range" on a 47-bit kernel, as on the
    # daily bootstrap host). Probe it at configure time and register the
    # binary only where it can run.
    set(ECU_TSAN_RUNS 1)
    if(ECU_SETARCH)
        set(_tsan_probe_src ${CMAKE_CURRENT_BINARY_DIR}/tsan_probe.c)
        file(WRITE ${_tsan_probe_src} "int main(void) { return 0; }\n")
        execute_process(COMMAND ${CMAKE_C_COMPILER} -fsanitize=thread
                ${_tsan_probe_src} -o ${CMAKE_CURRENT_BINARY_DIR}/tsan_probe
            RESULT_VARIABLE _tsan_compiles OUTPUT_QUIET ERROR_QUIET)
        if(_tsan_compiles EQUAL 0)
            execute_process(COMMAND ${ECU_SETARCH} ${CMAKE_SYSTEM_PROCESSOR} -R
                    ${CMAKE_CURRENT_BINARY_DIR}/tsan_probe
                RESULT_VARIABLE ECU_TSAN_RUNS OUTPUT_QUIET ERROR_QUIET)
        endif()
        if(NOT ECU_TSAN_RUNS EQUAL 0)
            message(STATUS
                "ThreadSanitizer runtime unavailable; skipping test_vp37_snapshot_tsan")
        endif()
    endif()
    if(ECU_SETARCH AND ECU_TSAN_RUNS EQUAL 0)
        add_executable(test_vp37_snapshot_tsan
            ${VP37_SOURCE_DIR}/tests/test_vp37_snapshot.cpp ${ECU_VP37_SOURCES})
        target_compile_definitions(test_vp37_snapshot_tsan PRIVATE
            ECU_FUNCTIONAL_TESTS_ENABLED=1 VP37_TEST_DELAY_HOOK=1
            VP37_SNAPSHOT_TEST_STEPS=20000U)
        target_compile_options(test_vp37_snapshot_tsan PRIVATE
            -fsanitize=thread -fno-omit-frame-pointer
            $<$<COMPILE_LANG_AND_ID:C,GNU>:-Wno-tsan>
            $<$<COMPILE_LANG_AND_ID:CXX,GNU>:-Wno-tsan>)
        target_link_options(test_vp37_snapshot_tsan PRIVATE -fsanitize=thread
            "-Wl,--wrap=hal_delay_us")
        target_link_libraries(test_vp37_snapshot_tsan PRIVATE ecu_mock)
        add_test(NAME test_vp37_snapshot_tsan COMMAND ${ECU_SETARCH}
            ${CMAKE_SYSTEM_PROCESSOR} -R $<TARGET_FILE:test_vp37_snapshot_tsan>)
        set_tests_properties(test_vp37_snapshot_tsan PROPERTIES
            LABELS "sanitizer" ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1")
    endif()
endif()
add_executable(test_tests_registry test_tests_registry.cpp
    ${ECU_TEST_FIXTURE_SOURCES})
target_compile_definitions(test_tests_registry
    PRIVATE ECU_FUNCTIONAL_TESTS_ENABLED=1 ECU_SC_TESTS_RPM_INTERLOCK=1)
target_link_libraries(test_tests_registry PRIVATE ecu_mock)
# The configurator's engine-speed interlock is a build option; the bench turns
# it off because a generator feeds RPM with no engine turning.
add_executable(test_tests_registry_no_interlock test_tests_registry.cpp
    ${ECU_TEST_FIXTURE_SOURCES})
target_compile_definitions(test_tests_registry_no_interlock
    PRIVATE ECU_FUNCTIONAL_TESTS_ENABLED=1 ECU_SC_TESTS_RPM_INTERLOCK=0)
target_link_libraries(test_tests_registry_no_interlock PRIVATE ecu_mock)
if(UNIX AND NOT APPLE AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    foreach(runner test_tests_registry test_tests_registry_no_interlock)
        target_compile_definitions(${runner} PRIVATE ECU_TEST_CLOCK_INTERLEAVING=1)
        target_link_options(${runner} PRIVATE
            "-Wl,--wrap=hal_millis" "-Wl,--wrap=testsWorkersManualStep"
            "-Wl,--wrap=vp37AdapterExecuteParked")
    endforeach()
endif()
# The release at zero demand is a build option; this binary compiles the VP37
# units with it off and checks that the bottom is held under drive instead.
add_executable(test_vp37_hold_at_min
    ${VP37_SOURCE_DIR}/tests/test_vp37_hold_at_min.cpp ${ECU_VP37_SOURCES})
target_compile_definitions(test_vp37_hold_at_min
    PRIVATE VP37_PWM_DISABLE_AT_MIN_POSITION=0)
target_link_libraries(test_vp37_hold_at_min PRIVATE ecu_mock)
add_test(NAME test_vp37_hold_at_min COMMAND test_vp37_hold_at_min)
add_test(NAME test_tests_registry COMMAND test_tests_registry)
add_test(NAME test_tests_console COMMAND ${CMAKE_COMMAND}
    "-DREGISTRY_TEST=$<TARGET_FILE:test_tests_registry>"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/check_tests_console.cmake")
add_test(NAME test_tests_registry_no_interlock
    COMMAND test_tests_registry_no_interlock)
add_executable(test_test_runner
    ../../common/test_runner/tests/test_test_runner.cpp ${TEST_RUNNER_SOURCES})
target_link_libraries(test_test_runner PRIVATE ecu_mock)
add_test(NAME test_test_runner COMMAND test_test_runner)
add_executable(test_tests_replies test_tests_replies.c
    ../../common/tests/hal_mock_c_bridge.cpp ${ECU_TEST_FIXTURE_SOURCES})
target_compile_definitions(test_tests_replies PRIVATE
    ECU_FUNCTIONAL_TESTS_ENABLED=1)
target_link_libraries(test_tests_replies PRIVATE ecu_mock)
add_test(NAME test_tests_replies COMMAND test_tests_replies)
add_ecu_test(test_rpm)

if(UNIX)
    add_executable(misra_cppcheck_stub misra_cppcheck_stub.c)
    add_test(NAME test_misra_inputs COMMAND ${CMAKE_COMMAND}
        "-DMISRA_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/../misra/check_misra.sh"
        "-DCPPCHECK_STUB=$<TARGET_FILE:misra_cppcheck_stub>"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_misra_inputs.cmake")
    set_tests_properties(test_misra_inputs PROPERTIES LABELS "static-analysis")
    add_test(NAME test_bootstrap_dependencies
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/test_bootstrap_dependencies.sh")
endif()
