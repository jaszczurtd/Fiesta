# Run PMD only on a temporary Git repository. The real checkout supplies
# the scope inventory and tool paths, never the input of an actual PMD run.
cmake_minimum_required(VERSION 3.22)
if(NOT FIESTA_ROOT OR NOT FIESTA_HAL_ROOT OR NOT FIESTA_MODULE_TOOL OR NOT FIESTA_JH
   OR NOT WORK_DIR OR NOT CHECK MATCHES "^(gate|pmd)$")
    message(FATAL_ERROR "Run the CPD tests through CTest")
endif()
find_program(git git REQUIRED)
file(REAL_PATH "${FIESTA_ROOT}" root)
file(REAL_PATH "${FIESTA_HAL_ROOT}" hal)
set(ENV{JH_EXECUTABLE} "${FIESTA_JH}")
set(ENV{JH_EXECUTABLE_ROOT} "${hal}")
set(ENV{FIESTA_HAL_ROOT} "${hal}")
set(ENV{FIESTA_MODULE_TOOL} "${FIESTA_MODULE_TOOL}")
set(ENV{PYTHONDONTWRITEBYTECODE} 1)
set(work "${WORK_DIR}/fixture")
set(repo "${work}/source tree")
set(output "${work}/reports")
set(runner "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/../scripts/fiesta_cpd.cmake" --)
set(scan ${runner} --repo-root "${repo}" --output-dir "${output}")
include("${CMAKE_CURRENT_LIST_DIR}/git_fixture.cmake")

function(run expected)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${work}" TIMEOUT 120
        RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code STREQUAL "${expected}")
        message(FATAL_ERROR "${ARGN}: expected exit ${expected}, got ${code}\n${out}\n${err}")
    endif()
    set(stdout "${out}" PARENT_SCOPE)
    set(stderr "${err}" PARENT_SCOPE)
endfunction()

function(require_text text fragment)
    string(FIND "${text}" "${fragment}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "Missing '${fragment}' in:\n${text}")
    endif()
endfunction()

function(setup first second)
    file(REMOVE_RECURSE "${work}")
    file(MAKE_DIRECTORY "${repo}/src/${first}" "${repo}/src/${second}")
    run(0 "${git}" init -q "${repo}")
    file(WRITE "${repo}/modules.json" "{\"schemaVersion\":1,\"modules\":["
        "{\"name\":\"${first}\",\"kind\":\"host-app\"},"
        "{\"name\":\"${second}\",\"kind\":\"host-app\"}]}\n")
endfunction()

if(CHECK STREQUAL "pmd")
    include("${CMAKE_CURRENT_LIST_DIR}/test_cpd_pmd.cmake")
    return()
endif()

setup(A B)
foreach(path src/A/a.c src/A/tests/test_a.cpp src/B/b.cpp src/common/root.c
             src/common/x/c.c src/common/tests/helper.c tests/glyph.c tests/fixtures/input.cpp scripts/tool.py
             src/ECU/scripts/systemd/send.py legacy/old.cpp
             src/A/build/CMakeFiles/CMakeCCompilerId.c src/B/gone.c)
    file(WRITE "${repo}/${path}" "int f(void) { return 0; }\n")
endforeach()
file(WRITE "${repo}/.gitignore" "build/\n")
run(0 "${git}" -C "${repo}" add -A)
file(REMOVE "${repo}/src/B/gone.c")
file(WRITE "${repo}/src/B/untracked.c" "int g(void) { return 1; }\n")
run(0 "${FIESTA_MODULE_TOOL}" cpd-scopes "${repo}")
string(JSON same EQUAL "${stdout}" [=[
[
  {"label":"production_A","language":"cpp","minimumTokens":100,"sources":["src/A/a.c"]},
  {"label":"production_B","language":"cpp","minimumTokens":100,"sources":["src/B/b.cpp","src/B/untracked.c"]},
  {"label":"production_common","language":"cpp","minimumTokens":100,"sources":["src/common/root.c"]},
  {"label":"production_common_x","language":"cpp","minimumTokens":100,"sources":["src/common/x/c.c"]},
  {"label":"tests","language":"cpp","minimumTokens":100,"sources":["src/A/tests/test_a.cpp","src/common/tests/helper.c","tests/fixtures/input.cpp","tests/glyph.c"]},
  {"label":"python","language":"python","minimumTokens":50,"sources":["scripts/tool.py","src/ECU/scripts/systemd/send.py"]}
]
]=])
if(NOT same)
    message(FATAL_ERROR "Unexpected scopes: ${stdout}")
endif()
file(WRITE "${repo}/src/Unknown/u.c" "int u;\n")
run(1 "${FIESTA_MODULE_TOOL}" cpd-scopes "${repo}")
require_text("${stderr}" "not a module in modules.json")

# Independently classify every tracked and non-ignored untracked Fiesta file.
# Preserve the order of scopes and paths, and require the complete inventory.
file(READ "${root}/modules.json" registry)
string(JSON count LENGTH "${registry}" modules)
math(EXPR last "${count} - 1")
set(modules "")
foreach(i RANGE 0 ${last})
    string(JSON name GET "${registry}" modules ${i} name)
    list(APPEND modules "${name}")
endforeach()
execute_process(COMMAND "${git}" -C "${root}" ls-files -z --cached --others --exclude-standard
    OUTPUT_FILE "${work}/inventory" COMMAND_ERROR_IS_FATAL ANY)
file(STRINGS "${work}/inventory" inventory ENCODING UTF-8 NEWLINE_CONSUME)
list(REMOVE_DUPLICATES inventory)
list(SORT inventory)
set(expected "")
foreach(path IN LISTS inventory)
    if(NOT EXISTS "${root}/${path}" OR IS_DIRECTORY "${root}/${path}")
        continue()
    endif()
    string(TOLOWER "${path}" lower)
    if(lower MATCHES "[.]py$")
        list(APPEND files_python "${path}")
    elseif(lower MATCHES "[.](cc|c|cpp|cxx)$" AND path MATCHES "^tests/")
        list(APPEND files_tests "${path}")
    elseif(lower MATCHES "[.](cc|c|cpp|cxx)$" AND path MATCHES "^(src|tools)/([^/]+)/")
        set(base "${CMAKE_MATCH_1}")
        set(top "${CMAKE_MATCH_2}")
        if(path MATCHES "/tests/")
            list(APPEND files_tests "${path}")
            continue()
        elseif(base STREQUAL "tools")
            set(label "tools_${top}")
        elseif(top STREQUAL "common")
            set(label common)
            if(path MATCHES "^src/common/([^/]+)/")
                string(APPEND label "_${CMAKE_MATCH_1}")
            endif()
        elseif(top IN_LIST modules)
            set(label "${top}")
        else()
            message(FATAL_ERROR "Unregistered module: ${path}")
        endif()
        list(APPEND expected "production_${label}")
        list(APPEND files_production_${label} "${path}")
    endif()
endforeach()
list(REMOVE_DUPLICATES expected)
list(SORT expected)
list(APPEND expected tests python)
foreach(required production_ECU production_SerialConfigurator tests python)
    if(NOT required IN_LIST expected OR NOT files_${required})
        message(FATAL_ERROR "Missing repository scope: ${required}")
    endif()
endforeach()
run(0 "${FIESTA_MODULE_TOOL}" cpd-scopes "${root}")
set(scopes "${stdout}")
string(JSON size LENGTH "${scopes}")
list(LENGTH expected count)
if(NOT size EQUAL count)
    message(FATAL_ERROR "Expected ${expected}, got ${size} scopes")
endif()
set(index 0)
foreach(label IN LISTS expected)
    string(JSON scope GET "${scopes}" ${index})
    math(EXPR index "${index} + 1")
    string(JSON name GET "${scope}" label)
    string(JSON language GET "${scope}" language)
    string(JSON tokens GET "${scope}" minimumTokens)
    if(NOT name STREQUAL label)
        message(FATAL_ERROR "Expected ${label}, got ${name}")
    endif()
    if(label STREQUAL "python")
        if(NOT language STREQUAL "python" OR NOT tokens EQUAL 50)
            message(FATAL_ERROR "Incorrect Python settings: ${scope}")
        endif()
    elseif(NOT language STREQUAL "cpp" OR NOT tokens EQUAL 100)
        message(FATAL_ERROR "Incorrect C/C++ settings: ${scope}")
    endif()
    string(JSON n LENGTH "${scope}" sources)
    math(EXPR last "${n} - 1")
    set(files "")
    foreach(i RANGE 0 ${last})
        string(JSON path GET "${scope}" sources ${i})
        if(path MATCHES "^src/JaszczurHAL/")
            message(FATAL_ERROR "HAL source inside Fiesta scan: ${path}")
        endif()
        list(APPEND files "${path}")
    endforeach()
    if(NOT files STREQUAL files_${label})
        message(FATAL_ERROR "${label}: expected [${files_${label}}], got [${files}]")
    endif()
endforeach()

# Keep policy switches out of the public interface. A single group blocks
# the gate, while every scope must still reach the scanner.
run(0 ${runner} --help)
string(TOLOWER "${stdout}" help)
if(help MATCHES "baseline|exclude|allow|ignore|minimum")
    message(FATAL_ERROR "Unexpected policy override in ${help}")
endif()
setup(ECU SerialConfigurator)
foreach(path src/ECU/a.c src/ECU/b.c src/SerialConfigurator/c.cpp src/ECU/tests/t.cpp)
    file(WRITE "${repo}/${path}" "int f(void) { return 0; }\n")
endforeach()
set(fake "${work}/fake-pmd")
file(WRITE "${fake}" [=[
#!/usr/bin/env bash
set -eu
[[ "$1" == cpd && "$2" == --minimum-tokens && "$3" == 100 && "$4" == --language && "$5" == cpp ]]
[[ "$6" == --file-list && "$8" == --format && "$9" == xml && "${10}" == --report-file ]]
label="$(basename "$7" _sources.txt)"
echo "$label" >> "$FIESTA_CPD_CALLS"
{
    echo '<pmd-cpd>'
    if [[ "$label" == production_ECU && "$FIESTA_CPD_DUPLICATE" == yes ]]; then
        for file in a b; do
            echo "<file path=\"src/ECU/$file.c\" totalNumberOfTokens=\"200\"/>"
        done
        echo '<duplication tokens="120" lines="9">'
        for file in a b; do
            echo "<file path=\"src/ECU/$file.c\" line=\"1\" begintoken=\"1\" endtoken=\"120\"/>"
        done
        echo '</duplication>'
    fi
    echo '</pmd-cpd>'
} > "${11}"
]=])
file(CHMOD "${fake}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
set(ENV{FIESTA_CPD_CALLS} "${work}/calls")
set(ENV{FIESTA_CPD_DUPLICATE} yes)
run(1 ${scan} --pmd "${fake}")
require_text("${stdout}" "120 tokens: src/ECU/a.c:1 <-> src/ECU/b.c:1")
require_text("${stderr}" "CPD gate failed with 1 duplicate group(s)")
file(REMOVE "${work}/calls")
set(ENV{FIESTA_CPD_DUPLICATE} no)
run(0 ${scan} --pmd "${fake}")
file(STRINGS "${work}/calls" calls)
if(NOT calls STREQUAL "production_ECU;production_SerialConfigurator;tests")
    message(FATAL_ERROR "Missing scans: ${calls}")
endif()
require_text("${stdout}" "CPD gate passed: no duplicate groups in 3 scans.")
file(REMOVE_RECURSE "${work}")
