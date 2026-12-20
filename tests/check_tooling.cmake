# Run the tooling suite from the checkout or a separate host build directory.
cmake_minimum_required(VERSION 3.22)
set(options "")
set(suite tooling-tests)
if(FIESTA_VSCODE_ONLY)
    set(suite vscode-tests)
    list(APPEND options -DFIESTA_VSCODE_ONLY=ON)
else()
    list(APPEND options -DFIESTA_VSCODE_ONLY=OFF)
endif()
if(NOT FIESTA_TOOLING_BUILD_DIR)
    set(FIESTA_TOOLING_BUILD_DIR "${CMAKE_CURRENT_LIST_DIR}/../.build/${suite}")
endif()
set(hal "$ENV{FIESTA_HAL_ROOT}")
if(NOT hal)
    set(hal "${CMAKE_CURRENT_LIST_DIR}/../src/JaszczurHAL")
endif()
if(Python3_EXECUTABLE)
    list(APPEND options "-DPython3_EXECUTABLE=${Python3_EXECUTABLE}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}"
    -B "${FIESTA_TOOLING_BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release "-DFIESTA_HAL_ROOT=${hal}"
    ${options} COMMAND_ERROR_IS_FATAL ANY)
if(NOT FIESTA_VSCODE_ONLY)
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${FIESTA_TOOLING_BUILD_DIR}"
        --config Release --parallel 4 COMMAND_ERROR_IS_FATAL ANY)
endif()
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${FIESTA_TOOLING_BUILD_DIR}"
    -C Release --output-on-failure --no-tests=error COMMAND_ERROR_IS_FATAL ANY)
