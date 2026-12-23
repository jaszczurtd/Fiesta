cmake_minimum_required(VERSION 3.22)

function(run)
    execute_process(COMMAND ${ARGV} WORKING_DIRECTORY "${repo}" TIMEOUT 180
        OUTPUT_VARIABLE output ERROR_VARIABLE error RESULT_VARIABLE status)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "${ARGV} failed (${status})\n${output}\n${error}")
    endif()
    set(stdout "${output}" PARENT_SCOPE)
endfunction()

function(sync)
    run("${CMAKE_COMMAND}" -P scripts/sync_vscode_projects.cmake -- ${ARGV})
endfunction()

if(CHECK MATCHES "^stage_")
    include("${CMAKE_CURRENT_LIST_DIR}/test_vscode_stage.cmake")
else()
    include("${CMAKE_CURRENT_LIST_DIR}/test_vscode_${CHECK}.cmake")
endif()
