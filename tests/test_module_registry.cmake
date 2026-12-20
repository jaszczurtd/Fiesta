# Production files are read-only. Test publication and Bash quoting in an
# independent registry with different lists for firmware, host and analysis.
set(tokens src/common/scDefinitions/sc_fiesta_module_tokens.h)
set(table src/SerialConfigurator/src/core/sc_module_table.h)
set(fragment src/common/scripts/fiesta-modules.sh)
set(repo "${work}/module repository")
set(tool "${FIESTA_MODULE_TOOL}" --repo-root "${repo}")
set(sample [=[
{"schemaVersion":1,"modules":[
 {"name":"ECU","kind":"firmware","token":"ECU","macro":"ECU",
  "serialConfigurator":{"index":0,"displayName":"ECU","tests":true},
  "hostTests":"build_test","analysis":["cppcheck"]},
 {"name":"Fiesta_clock","kind":"firmware","token":"RTC_CLK","macro":"CLOCK",
  "serialConfigurator":{"index":1,"displayName":"RTC_Clock"}},
 {"name":"Adjustometer","kind":"firmware","token":"ADJ","macro":"ADJUSTOMETER",
  "hostTests":"build_test"},
 {"name":"SerialConfigurator","kind":"host-app","hostTests":"build"}
]}
]=])

function(identity name product)
    string(REPLACE " " "_" hint "${product}")
    file(WRITE "${repo}/src/${name}/.vscode/jaszczurhal.project.json"
        "{\"identity\":{\"enabled\":true,\"usbManufacturer\":\"Jaszczur\","
        "\"usbProduct\":\"${product}\",\"byIdHint\":\"${hint}\"}}\n")
endfunction()

identity(ECU "Fiesta ECU")
identity(Fiesta_clock "Fiesta RTC Clock")
identity(Adjustometer "Fiesta Adjustometer")
foreach(relative "${tokens}" "${table}" "${fragment}")
    get_filename_component(directory "${repo}/${relative}" DIRECTORY)
    file(MAKE_DIRECTORY "${directory}")
endforeach()
file(WRITE "${repo}/modules.json" "${sample}")
run(1 ${tool} --check)
run(0 ${tool})
run(0 ${tool} --check)
string(JSON quoted SET "${sample}" modules 2 token "\"A&D\"")
file(WRITE "${repo}/modules.json" "${quoted}")
run(1 ${tool} --check)
run(0 ${tool})
run(0 ${tool} --check)

find_program(bash bash REQUIRED)
file(WRITE "${work}/read.sh" [=[
source "$1"
printf '%s\n' "${FIESTA_FIRMWARE_MODULES[*]}"
printf '%s\n' "${FIESTA_HOST_TEST_MODULES[*]}"
printf '%s\n' "${FIESTA_CPPCHECK_MODULES[*]}"
fiesta_module_token_for Adjustometer
fiesta_module_token_for SerialConfigurator || echo no-token
]=])
run(0 "${bash}" "${work}/read.sh" "${repo}/${fragment}")
set(expected [=[ECU Fiesta_clock Adjustometer
ECU:src/ECU:src/ECU/build_test Adjustometer:src/Adjustometer:src/Adjustometer/build_test SerialConfigurator:src/SerialConfigurator:src/SerialConfigurator/build
ECU
A&D
no-token
]=])
if(NOT stdout STREQUAL expected)
    message(FATAL_ERROR "Wrong Bash lists or token:\n${stdout}")
endif()

run(0 "${FIESTA_MODULE_TOOL}" --repo-root "${root}" --check)
string(JSON count LENGTH "${registry}" outputs)
math(EXPR last "${count} - 1")
string(ASCII 1 first_ascii)
string(ASCII 127 last_ascii)
set(files "")
foreach(i RANGE 0 ${last})
    string(JSON relative MEMBER "${registry}" outputs ${i})
    string(JSON content GET "${registry}" outputs "${relative}")
    list(APPEND files "${relative}")
    if(content MATCHES "[^${first_ascii}-${last_ascii}]")
        message(FATAL_ERROR "${relative}: non-ASCII generated content")
    endif()
    file(READ "${root}/${relative}" tracked)
    if(NOT content STREQUAL tracked)
        message(FATAL_ERROR "${relative}: generated file is out of date")
    endif()
endforeach()
find_program(formatter clang-format)
foreach(relative "${tokens}" "${table}" "${fragment}")
    if(NOT relative IN_LIST files)
        message(FATAL_ERROR "Missing generated file: ${relative}")
    endif()
    if(formatter AND relative MATCHES "[.]h$")
        run(0 "${formatter}" "${root}/${relative}")
        file(READ "${root}/${relative}" tracked)
        if(NOT stdout STREQUAL tracked)
            message(FATAL_ERROR "clang-format would modify ${relative}")
        endif()
    endif()
endforeach()

function(same_set actual expected label)
    list(REMOVE_DUPLICATES actual)
    list(REMOVE_DUPLICATES expected)
    list(SORT actual)
    list(SORT expected)
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "${label}: expected [${expected}], got [${actual}]")
    endif()
endfunction()

set(workflows "${root}/.github/workflows")
file(STRINGS "${workflows}/firmware-build-scripts.yml" lines)
set(matrix "")
set(indent "")
foreach(line IN LISTS lines)
    if(indent)
        if(NOT line MATCHES "^${indent}  - ([^ \t]+)")
            break()
        endif()
        list(APPEND matrix "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^([ \t]+)module:$")
        set(indent "${CMAKE_MATCH_1}")
    endif()
endforeach()
same_set("${matrix}" "${ci_firmware}" "Firmware matrix")
file(READ "${workflows}/firmware-build-scripts.yml" workflow)
string(REGEX MATCHALL "--input-root src/[^ \t\n\r]+" inputs "${workflow}")
list(TRANSFORM inputs REPLACE "^--input-root src/" "")
same_set("${inputs}" "${ci_modules};common" "Effective feature roots")

file(READ "${workflows}/windows-firmware.yml" workflow)
if(NOT workflow MATCHES "\\$modules = @\\(([^)]*)\\)")
    message(FATAL_ERROR "Missing Windows module list")
endif()
string(REGEX MATCHALL "'[^']+'" windows "${CMAKE_MATCH_1}")
list(TRANSFORM windows REPLACE "'" "")
same_set("${windows}" "${ci_firmware}" "Windows firmware modules")

function(require_text path needle)
    file(READ "${path}" text)
    string(FIND "${text}" "${needle}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "${path}: missing '${needle}'")
    endif()
endfunction()

set(ecu "${workflows}/ecu-tests.yml")
foreach(path "${root}/runalltests.sh" "${ecu}")
    require_text("${path}" "cmake -DFIESTA_TOOL_MEMCHECK=ON -P scripts/fiesta_tool.cmake")
    require_text("${path}" "cmake -P tests/check_tooling.cmake")
endforeach()

# Keep both path filters in step with modules read directly in host tests
# and firmware visited indirectly through the registry.
file(GLOB suite LIST_DIRECTORIES false "${root}/tests/*.py" "${root}/tests/*.cmake"
    "${root}/tests/*.c" "${root}/tests/*.cpp" "${root}/tests/CMakeLists.txt")
set(read "")
foreach(path IN LISTS suite)
    file(READ "${path}" text)
    foreach(name IN LISTS modules)
        if(IS_DIRECTORY "${root}/src/${name}" AND text MATCHES "src/${name}([^a-zA-Z0-9_]|$)")
            list(APPEND read "${name}")
        endif()
    endforeach()
endforeach()
foreach(required ECU Clocks Fiesta_clock)
    if(NOT required IN_LIST read)
        message(FATAL_ERROR "Host tests no longer cover src/${required}")
    endif()
endforeach()
set(paths modules.json)
foreach(name IN LISTS read firmware)
    list(APPEND paths "src/${name}/**")
endforeach()
list(REMOVE_DUPLICATES paths)
file(STRINGS "${ecu}" lines)
set(event "")
foreach(line IN LISTS lines)
    if(line MATCHES "^  (push|pull_request):$")
        set(event "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^[^ ]|^  [^ ]")
        set(event "")
    elseif(event AND line MATCHES "^ +-[ \t]+\"([^\"]+)\"")
        list(APPEND paths_${event} "${CMAKE_MATCH_1}")
    endif()
endforeach()
foreach(event push pull_request)
    foreach(path IN LISTS paths)
        if(NOT path IN_LIST paths_${event})
            message(FATAL_ERROR "${event} filter missing ${path}")
        endif()
        list(FIND paths_${event} "${path}" index)
        list(REMOVE_AT paths_${event} ${index})
        if(path IN_LIST paths_${event})
            message(FATAL_ERROR "${event} filter lists ${path} more than once")
        endif()
    endforeach()
endforeach()

# Fresh CI checkouts must fetch HAL dependencies before the first build.
require_text("${root}/src/common/scripts/ensure-jaszczurhal-dependencies.sh"
    [=["$JASZCZURHAL_DIR/scripts/jh" --version]=])
file(GLOB jobs "${workflows}/*.yml")
foreach(path IN LISTS jobs)
    file(READ "${path}" text)
    string(REGEX MATCH "cmake -S src/|jh-vscode (build|clean)|generate_hal_features[.]py|jh feature lint" first "${text}")
    if(first)
        string(FIND "${text}" "${first}" position)
        string(SUBSTRING "${text}" 0 ${position} before)
        set(helper "ensure-jaszczurhal-dependencies.sh")
        if(first STREQUAL "cmake -S src/")
            string(APPEND helper " src/JaszczurHAL host")
        endif()
        string(FIND "${before}" "${helper}" fetch)
        if(fetch EQUAL -1)
            message(FATAL_ERROR "${path}: expected ${helper} before ${first}")
        endif()
    endif()
endforeach()

# Use a private build so this test never reconfigures the tool used by
# concurrently running tests.
set(ENV{FIESTA_HAL_ROOT} "${hal}")
run(0 "${CMAKE_COMMAND}" -DFIESTA_TOOL_TESTS=ON "-DFIESTA_TOOL_BUILD_DIR=${work}/native"
    -P "${root}/scripts/fiesta_tool.cmake")
