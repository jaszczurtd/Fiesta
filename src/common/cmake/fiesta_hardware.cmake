include_guard(GLOBAL)

# Host builds and MISRA both use the assembly selected in the tracked
# manifest. A missing selection lets HAL choose a single assembly.
function(fiesta_manifest_assembly output manifest)
    set(assembly "")
    if(EXISTS "${manifest}")
        file(READ "${manifest}" json)
        string(JSON kind TYPE "${json}")
        if(NOT kind STREQUAL "OBJECT")
            message(FATAL_ERROR "${manifest}: expected a project object")
        endif()
        string(JSON type ERROR_VARIABLE missing TYPE "${json}" assembly)
        if(NOT missing)
            if(NOT type STREQUAL "STRING")
                message(FATAL_ERROR "${manifest}: expected an assembly name")
            endif()
            string(JSON assembly GET "${json}" assembly)
        endif()
    endif()
    set(${output} "${assembly}" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    cmake_minimum_required(VERSION 3.22)
    fiesta_manifest_assembly(selected "${FIESTA_MANIFEST}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${selected}" COMMAND_ERROR_IS_FATAL ANY)
    return()
endif()

# fiesta_hardware_header(<out-var> <module dir> <JaszczurHAL root>)
#
# Resolves the assembly of the module's device_tree.json into jh_hardware.h
# and stores the header's path in <out-var>. Host tests and static analysis
# load that header, so they see the JH_HW_* values the firmware is built
# with. Only the early header is written: the mock build keeps its own board
# configuration. A change of the device tree, a binding or the HAL registries
# it read reconfigures the build.
function(fiesta_hardware_header OUT_VAR MODULE_DIR HAL_ROOT)
    include("${HAL_ROOT}/cmake/jh_hardware_config.cmake")
    set(_fiesta_hw_root "${CMAKE_BINARY_DIR}/.build")
    set(_fiesta_hw_out "${_fiesta_hw_root}/hardware")
    # A module with several assemblies resolves the one its manifest selects,
    # as the firmware does by default; a local developer selection does not
    # apply here.
    set(_fiesta_hw_manifest "${MODULE_DIR}/.vscode/jaszczurhal.project.json")
    set(_fiesta_hw_assembly_args)
    fiesta_manifest_assembly(_fiesta_hw_assembly "${_fiesta_hw_manifest}")
    if(NOT _fiesta_hw_assembly STREQUAL "")
        set(_fiesta_hw_assembly_args ASSEMBLY "${_fiesta_hw_assembly}")
    endif()
    jh_resolve_hardware_header(_fiesta_hw_header ROOT "${HAL_ROOT}"
        CONFIG_DIR "${MODULE_DIR}" ${_fiesta_hw_assembly_args}
        OUTPUT_ROOT "${_fiesta_hw_root}" OUTPUT_DIR "${_fiesta_hw_out}")
    if(EXISTS "${_fiesta_hw_manifest}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_fiesta_hw_manifest}")
    endif()
    set(${OUT_VAR} "${_fiesta_hw_header}" PARENT_SCOPE)
endfunction()

# fiesta_include_hardware_header(<header> <target>...)
#
# Every unit of the targets and of their consumers loads <header> first, as
# the firmware build loads it before the project configuration.
function(fiesta_include_hardware_header HEADER)
    foreach(_fiesta_hw_target IN LISTS ARGN)
        if(MSVC)
            target_compile_options(${_fiesta_hw_target} PUBLIC "/FI${HEADER}")
        else()
            target_compile_options(${_fiesta_hw_target} PUBLIC -include "${HEADER}")
        endif()
    endforeach()
endfunction()
