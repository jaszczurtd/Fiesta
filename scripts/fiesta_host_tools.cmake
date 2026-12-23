# Reuse a prepared CLI only when it belongs to the selected checkout.
# A bootstrap failure always belongs to that checkout; never switch engines.
function(fiesta_jh output hal build)
    if(EXISTS "$ENV{JH_EXECUTABLE}" AND IS_DIRECTORY "$ENV{JH_EXECUTABLE_ROOT}")
        file(REAL_PATH "$ENV{JH_EXECUTABLE_ROOT}" owner)
        if(owner STREQUAL hal)
            file(REAL_PATH "$ENV{JH_EXECUTABLE}" executable)
            set(${output} "${executable}" PARENT_SCOPE)
            return()
        endif()
    endif()
    file(MAKE_DIRECTORY "${build}")
    string(RANDOM LENGTH 16 token)
    set(result "${build}/jh-${token}.txt")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DJH_ROOT=${hal}"
        "-DJH_RESULT_FILE=${result}" -P "${hal}/scripts/jh_bootstrap.cmake"
        COMMAND_ERROR_IS_FATAL ANY)
    file(STRINGS "${result}" executable LIMIT_COUNT 1 ENCODING UTF-8)
    file(REMOVE "${result}")
    set(${output} "${executable}" PARENT_SCOPE)
endfunction()

function(fiesta_module_tool output)
    set(executable "$ENV{FIESTA_MODULE_TOOL}")
    if(NOT executable)
        execute_process(COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/fiesta_tool.cmake"
            OUTPUT_VARIABLE executable OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    endif()
    set(${output} "${executable}" PARENT_SCOPE)
endfunction()
