# Never inherit the caller's index, hook path or repository template.
# This file runs only inside a single CTest script process.
include_guard(GLOBAL)
execute_process(COMMAND git rev-parse --local-env-vars
    OUTPUT_VARIABLE git_environment COMMAND_ERROR_IS_FATAL ANY)
string(REPLACE "\n" ";" git_environment "${git_environment}")
foreach(name IN LISTS git_environment)
    unset(ENV{${name}})
endforeach()
unset(ENV{GIT_TEMPLATE_DIR})
set(ENV{GIT_CONFIG_NOSYSTEM} 1)
string(RANDOM LENGTH 16 git_id)
set(ENV{GIT_CONFIG_GLOBAL} "${CMAKE_CURRENT_BINARY_DIR}/empty-${git_id}.gitconfig")
set(ENV{GIT_ALLOW_PROTOCOL} none)
