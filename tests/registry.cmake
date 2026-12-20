# Run each check against the live registry so a changed modules.json does
# not require a separate configure step.
cmake_minimum_required(VERSION 3.22)
if(NOT CMAKE_SCRIPT_MODE_FILE)
    foreach(check configuration hardware registry)
        add_test(NAME test_module_${check}
            COMMAND "${CMAKE_COMMAND}"
                "-DFIESTA_ROOT=${FIESTA_ROOT}"
                "-DFIESTA_HAL_ROOT=${FIESTA_HAL_ROOT}"
                "-DFIESTA_MODULE_TOOL=${FIESTA_MODULE_TOOL}"
                "-DFIESTA_JH=${FIESTA_JH}"
                "-DCC=${CMAKE_C_COMPILER}" "-DCXX=${CMAKE_CXX_COMPILER}"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/test_module_${check}"
                "-DCHECK=${check}" -P "${CMAKE_CURRENT_LIST_FILE}")
    endforeach()
    return()
endif()

if(NOT FIESTA_ROOT OR NOT FIESTA_HAL_ROOT OR NOT FIESTA_MODULE_TOOL OR NOT FIESTA_JH
   OR NOT WORK_DIR OR NOT CHECK MATCHES "^(configuration|hardware|registry)$")
    message(FATAL_ERROR "Run the module checks through CTest")
endif()
file(REAL_PATH "${FIESTA_ROOT}" root)
file(REAL_PATH "${FIESTA_HAL_ROOT}" hal)
set(work "${WORK_DIR}/fixture")
file(REMOVE_RECURSE "${work}")
file(MAKE_DIRECTORY "${work}")

function(run expected)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${root}" TIMEOUT 180
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code STREQUAL "${expected}")
        message(FATAL_ERROR "${ARGN}: expected exit ${expected}, got ${code}\n${out}\n${err}")
    endif()
    set(stdout "${out}" PARENT_SCOPE)
    set(stderr "${err}" PARENT_SCOPE)
endfunction()

function(expect_json json expected)
    string(JSON actual GET "${json}" ${ARGN})
    string(JSON same EQUAL "${actual}" "${expected}")
    if(NOT same)
        message(FATAL_ERROR "${ARGN}: expected ${expected}, got ${actual}")
    endif()
endfunction()

run(0 "${FIESTA_MODULE_TOOL}" --repo-root "${root}" --json)
set(registry "${stdout}")
expect_json("${registry}" 1 schemaVersion)
string(JSON count LENGTH "${registry}" modules)
math(EXPR last "${count} - 1")
set(modules "")
set(firmware "")
set(ci_modules "")
set(ci_firmware "")
foreach(index RANGE 0 ${last})
    string(JSON definition GET "${registry}" modules ${index} definition)
    string(JSON name GET "${definition}" name)
    string(JSON kind GET "${definition}" kind)
    string(JSON ci ERROR_VARIABLE missing GET "${definition}" ci)
    list(APPEND modules "${name}")
    if(kind STREQUAL "firmware")
        list(APPEND firmware "${name}")
    endif()
    if((missing AND NOT kind STREQUAL "inactive") OR (NOT missing AND ci))
        list(APPEND ci_modules "${name}")
        if(kind STREQUAL "firmware")
            list(APPEND ci_firmware "${name}")
        endif()
    endif()
endforeach()
include("${CMAKE_CURRENT_LIST_DIR}/test_module_${CHECK}.cmake")
file(REMOVE_RECURSE "${work}")
