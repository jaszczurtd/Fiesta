cmake_minimum_required(VERSION 3.22)
project(FiestaToolingTests LANGUAGES NONE)
option(FIESTA_VSCODE_ONLY "Only validate VS Code projects and Git integration" OFF)
if(NOT FIESTA_VSCODE_ONLY)
    enable_language(C CXX)
endif()
enable_testing()
get_filename_component(FIESTA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(default_hal "${FIESTA_ROOT}/src/JaszczurHAL")
if(NOT "$ENV{FIESTA_HAL_ROOT}" STREQUAL "")
    set(default_hal "$ENV{FIESTA_HAL_ROOT}")
endif()
set(FIESTA_HAL_ROOT "${default_hal}" CACHE PATH "HAL checkout used by the host tests")
file(REAL_PATH "${FIESTA_HAL_ROOT}" FIESTA_HAL_ROOT)
set(ENV{FIESTA_HAL_ROOT} "${FIESTA_HAL_ROOT}")

include("${FIESTA_ROOT}/scripts/fiesta_host_tools.cmake")
fiesta_jh(FIESTA_JH "${FIESTA_HAL_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}")
set(ENV{JH_EXECUTABLE} "${FIESTA_JH}")
set(ENV{JH_EXECUTABLE_ROOT} "${FIESTA_HAL_ROOT}")
set(JH_EXECUTABLE "${FIESTA_JH}")

execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DFIESTA_TOOL_BUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/module-tool"
    -P "${FIESTA_ROOT}/scripts/fiesta_tool.cmake"
    OUTPUT_VARIABLE FIESTA_MODULE_TOOL OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
set(ENV{FIESTA_MODULE_TOOL} "${FIESTA_MODULE_TOOL}")

include(vscode.cmake)
if(NOT FIESTA_VSCODE_ONLY)
    include(clock.cmake)
    include(vehicle_fixtures.cmake)
    include(registry.cmake)
    include(setup.cmake)
    include(cpd.cmake)
endif()
