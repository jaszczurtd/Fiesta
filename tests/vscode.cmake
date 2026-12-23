cmake_minimum_required(VERSION 3.22)
if(NOT CMAKE_SCRIPT_MODE_FILE)
    if(EXISTS "${FIESTA_HAL_ROOT}/scripts/vscode_task_config.py" AND
       NOT EXISTS "${FIESTA_HAL_ROOT}/tools/jh/src/jh_ide_tasks.c")
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
    endif()
    foreach(check projects stale stage_clean stage_unstaged stage_sources stage_hook)
        add_test(NAME test_vscode_${check}
            COMMAND "${CMAKE_COMMAND}" "-DROOT=${FIESTA_ROOT}" "-DHAL=${FIESTA_HAL_ROOT}"
                "-DJH=${FIESTA_JH}" "-DTOOL=${FIESTA_MODULE_TOOL}"
                "-DPYTHON=${Python3_EXECUTABLE}" "-DCHECK=${check}"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/test_vscode_${check}"
                -P "${CMAKE_CURRENT_LIST_FILE}")
        set_tests_properties(test_vscode_${check} PROPERTIES LABELS "test_windows_vscode_projects")
    endforeach()
    set_tests_properties(test_vscode_stage_hook PROPERTIES
        SKIP_REGULAR_EXPRESSION "The hook requires Bash|Legacy hook requires Perl")
    return()
endif()

if(NOT ROOT OR NOT HAL OR NOT JH OR NOT TOOL OR NOT WORK OR
   NOT CHECK MATCHES "^(projects|stale|stage_(clean|unstaged|sources|hook))$")
    message(FATAL_ERROR "Run the VS Code tests through CTest")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/git_fixture.cmake")
set(ENV{JH_EXECUTABLE} "${JH}")
set(ENV{JH_EXECUTABLE_ROOT} "${HAL}")
set(ENV{FIESTA_MODULE_TOOL} "${TOOL}")
set(ENV{FIESTA_HAL_ROOT} "${HAL}")
if(PYTHON)
    set(ENV{FIESTA_LEGACY_PYTHON} "${PYTHON}")
    set(ENV{PYTHONDONTWRITEBYTECODE} 1)
endif()
unset(ENV{JASZCZURHAL_ROOT})

# Copy generator inputs, including untracked files during migrations, but
# no ignored port settings, deleted files or submodule contents.
string(RANDOM LENGTH 12 token)
set(repo "${WORK}/${token}")
file(MAKE_DIRECTORY "${repo}")
execute_process(COMMAND git -c core.quotepath=false ls-files --cached --others
    --exclude-standard -- .gitattributes .githooks scripts tools/modules modules.json src .vscode
    ":(exclude)src/JaszczurHAL" WORKING_DIRECTORY "${ROOT}"
    OUTPUT_VARIABLE paths ENCODING UTF-8 COMMAND_ERROR_IS_FATAL ANY)
string(REPLACE ";" "\\;" paths "${paths}")
string(REPLACE "\n" ";" paths "${paths}")
foreach(path IN LISTS paths)
    # A modern checkout must work without the legacy synchronizer or its
    # Python imports, even when the developer still has Python on PATH.
    if(EXISTS "${HAL}/tools/jh/src/jh_ide_tasks.c" AND path MATCHES "^scripts/.*[.]py$")
        continue()
    endif()
    if(EXISTS "${ROOT}/${path}" AND NOT IS_DIRECTORY "${ROOT}/${path}")
        get_filename_component(parent "${repo}/${path}" DIRECTORY)
        file(MAKE_DIRECTORY "${parent}")
        file(COPY_FILE "${ROOT}/${path}" "${repo}/${path}")
    endif()
endforeach()

# Windows directory junctions do not require the symlink privilege.
set(link "${repo}/src/JaszczurHAL")
if(WIN32)
    cmake_path(NATIVE_PATH link native_link)
    cmake_path(NATIVE_PATH HAL native_hal)
    execute_process(COMMAND cmd /d /c mklink /J "${native_link}" "${native_hal}"
        COMMAND_ERROR_IS_FATAL ANY)
else()
    file(CREATE_LINK "${HAL}" "${link}" SYMBOLIC)
endif()

# Run assertions in a child so a failed assertion also cleans up the copy.
execute_process(COMMAND "${CMAKE_COMMAND}" "-Drepo=${repo}" "-DHAL=${HAL}" "-DTOOL=${TOOL}"
    "-DCHECK=${CHECK}" -P "${CMAKE_CURRENT_LIST_DIR}/test_vscode_fixture.cmake"
    RESULT_VARIABLE status)
if(WIN32)
    execute_process(COMMAND cmd /d /c rmdir "${native_link}" COMMAND_ERROR_IS_FATAL ANY)
else()
    file(REMOVE "${link}")
endif()
file(REMOVE_RECURSE "${repo}")
if(NOT status STREQUAL "0")
    message(FATAL_ERROR "${CHECK} failed (${status})")
endif()
