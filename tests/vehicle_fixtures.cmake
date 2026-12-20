# Link the production modules with just the HAL sources each host test needs.
include("${FIESTA_HAL_ROOT}/cmake/jh_hardware_config.cmake")
include("${FIESTA_HAL_ROOT}/cmake/jh_host_warnings.cmake")
include("${FIESTA_HAL_ROOT}/cmake/jh_jhbase.cmake")
include("${FIESTA_HAL_ROOT}/cmake/jh_test_memory_limit.cmake")
jh_jhbase_include_dir(vehicle_jhbase)
jh_dependency_root(vehicle_dependencies)

function(fiesta_vehicle_test target module hardware)
    set(source "${FIESTA_ROOT}/src/${module}")
    add_executable(${target} ${ARGN})
    set_target_properties(${target} PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS ON
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    jh_enable_host_warnings(${target} ERRORS)
    target_compile_definitions(${target} PRIVATE HAL_TARGET_MOCK=1)
    # These harnesses use assert() even when CTest runs the Release build.
    target_compile_options(${target} PRIVATE -UNDEBUG -ffunction-sections -fdata-sections
        "-include${source}/hal_project_config.h")
    target_link_options(${target} PRIVATE -Wl,--gc-sections)
    if(hardware)
        target_include_directories(${target} PRIVATE "${FIESTA_HAL_ROOT}/src" "${source}"
            "${vehicle_dependencies}/third_party/cJSON" "${vehicle_jhbase}")
        target_compile_options(${target} PRIVATE -O2 -flto "-include${hardware}")
        target_link_options(${target} PRIVATE -flto)
    else()
        target_include_directories(${target} PRIVATE "${source}" "${FIESTA_HAL_ROOT}/src"
            "${vehicle_jhbase}")
    endif()
    jh_limit_test_memory(${target})
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES TIMEOUT 120)
endfunction()

fiesta_vehicle_test(test_clocks_simple_gauges Clocks ""
    "${FIESTA_ROOT}/src/Clocks/simpleGauge.cpp" fixtures/clocks_simple_gauges.cpp
    fixtures/clocks_display_text.cpp "${FIESTA_HAL_ROOT}/src/hal/core/hal_math.cpp")
fiesta_vehicle_test(test_clocks_temperature_display Clocks ""
    "${FIESTA_ROOT}/src/Clocks/tempGauge.cpp" fixtures/clocks_temperature_display.cpp
    fixtures/clocks_display_text.cpp "${FIESTA_HAL_ROOT}/src/hal/display/drivers/jh_gfx.cpp")

set(cadence_dir "${CMAKE_CURRENT_BINARY_DIR}/cadence")
jh_resolve_hardware_header(cadence_header ROOT "${FIESTA_HAL_ROOT}"
    CONFIG_DIR "${FIESTA_ROOT}/src/ECU" ASSEMBLY rp2350-plus
    OUTPUT_DIR "${cadence_dir}" OUTPUT_ROOT "${cadence_dir}")
foreach(bench IN ITEMS 0 1)
    fiesta_vehicle_test(test_start_cadence_${bench} ECU "${cadence_header}" fixtures/start_cadence.c)
    target_compile_definitions(test_start_cadence_${bench} PRIVATE ECU_FUNCTIONAL_TESTS_ENABLED=${bench})
endforeach()

# Keep each modified tree and its binding files local to its own test.
function(fiesta_can_test id module source node call one_shot)
    set(target test_can_hardware_${id})
    set(dir "${FIESTA_ROOT}/src/${module}")
    set(work "${CMAKE_CURRENT_BINARY_DIR}/generated/${target}")
    file(MAKE_DIRECTORY "${work}")
    set(manifest "${dir}/.vscode/jaszczurhal.project.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${manifest}" "${dir}/device_tree.json")
    file(READ "${manifest}" project)
    string(JSON assembly GET "${project}" assembly)
    file(READ "${dir}/device_tree.json" original)
    string(JSON tree SET "${original}" bindings "[]")
    string(JSON count ERROR_VARIABLE absent LENGTH "${original}" bindings)
    if(NOT absent AND count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(i RANGE 0 ${last})
            string(JSON path GET "${original}" bindings ${i})
            configure_file("${dir}/${path}" "${work}/binding-${i}.json" COPYONLY)
            string(JSON tree SET "${tree}" bindings ${i} "\"binding-${i}.json\"")
        endforeach()
    endif()
    string(JSON tree SET "${tree}" nodes "${node}" properties
        [[{"bitrateHz":250000,"oscillatorHz":16000000}]])
    file(CONFIGURE OUTPUT "${work}/device_tree.json" CONTENT "${tree}\n" @ONLY)
    jh_resolve_hardware_header(header ROOT "${FIESTA_HAL_ROOT}" ASSEMBLY "${assembly}"
        CONFIG_DIR "${work}" OUTPUT_DIR "${work}" OUTPUT_ROOT "${work}")

    # The independent expectations come from the selected assembly. Keeping
    # the real MCP2515 defaults linked makes a fallback fail at runtime.
    string(JSON bus GET "${original}" assemblies "${assembly}" nodes "${node}" bus)
    string(JSON index GET "${original}" assemblies "${assembly}" buses "${bus}" index)
    string(JSON cs GET "${original}" assemblies "${assembly}" nodes "${node}" pins cs)
    fiesta_vehicle_test(${target} "${module}" "${header}" "${dir}/${source}"
        fixtures/can_hardware.cpp "${FIESTA_HAL_ROOT}/src/hal/can/mcp2515/hal_can_mcp2515_config.cpp")
    string(TOUPPER "${id}" variant)
    target_compile_definitions(${target} PRIVATE TEST_CAN_${variant}=1 "CAN_INIT_CALL=${call}"
        EXPECTED_SPI_BUS=${index} EXPECTED_CS_PIN=${cs} EXPECTED_ONE_SHOT=${one_shot})
endfunction()

fiesta_can_test(ecu ECU can.c canMain "canInit(1)" false)
fiesta_can_test(obd ECU obd-2.c canObd "obdInit(1)" true)
fiesta_can_test(clocks Clocks can.cpp can "canInit()" false)
fiesta_can_test(fiesta_clock Fiesta_clock can.c can "clockCanInit()" true)
