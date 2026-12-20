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

# The binary and the sources that define its contracts must belong together.
if(EXISTS "$ENV{JH_EXECUTABLE}" AND IS_DIRECTORY "$ENV{JH_EXECUTABLE_ROOT}")
    file(REAL_PATH "$ENV{JH_EXECUTABLE_ROOT}" owner)
    if(owner STREQUAL FIESTA_HAL_ROOT)
        set(FIESTA_JH "$ENV{JH_EXECUTABLE}")
    endif()
endif()
if(NOT FIESTA_JH)
    set(result "${CMAKE_CURRENT_BINARY_DIR}/jh-path.txt")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DJH_ROOT=${FIESTA_HAL_ROOT}"
        "-DJH_RESULT_FILE=${result}" -P "${FIESTA_HAL_ROOT}/scripts/jh_bootstrap.cmake"
        COMMAND_ERROR_IS_FATAL ANY)
    file(STRINGS "${result}" FIESTA_JH LIMIT_COUNT 1 ENCODING UTF-8)
endif()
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
