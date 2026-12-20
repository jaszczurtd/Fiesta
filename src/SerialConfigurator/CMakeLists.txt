cmake_minimum_required(VERSION 3.22)

project(SerialConfigurator VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
find_package(Threads REQUIRED)

add_compile_options(-Wall -Wextra -Werror)
add_compile_definitions(_POSIX_C_SOURCE=200809L)

include("${CMAKE_CURRENT_SOURCE_DIR}/../common/cmake/fiesta_host_analysis.cmake")

# NVIDIA EGL noise uses suppression kinds (e.g. Memcheck:ReallocZero) that
# older Valgrind builds reject. Those entries live in their own file, added
# only when this Valgrind parses it.
set(_SC_VALGRIND_SUPP_NVIDIA
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/valgrind-nvidia.supp")
if(MEMORYCHECK_COMMAND)
    execute_process(
        COMMAND "${MEMORYCHECK_COMMAND}"
                "--tool=memcheck"
                "--leak-check=no"
                "--quiet"
                "--suppressions=${_SC_VALGRIND_SUPP_NVIDIA}"
                "${CMAKE_COMMAND}" -E true
        RESULT_VARIABLE _SC_VALGRIND_SUPP_PROBE_RC
        OUTPUT_QUIET
        ERROR_QUIET
    )
    if(_SC_VALGRIND_SUPP_PROBE_RC EQUAL 0)
        set(MEMORYCHECK_COMMAND_OPTIONS
            "${MEMORYCHECK_COMMAND_OPTIONS} --suppressions=${_SC_VALGRIND_SUPP_NVIDIA}")
    else()
        message(STATUS
            "Valgrind rejected tests/valgrind-nvidia.supp; memcheck runs without it")
    endif()
endif()

set(
    SC_JASZCZURHAL_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../JaszczurHAL"
    CACHE PATH
    "Path to JaszczurHAL repository root."
)

set(SC_JASZCZURHAL_INCLUDE_DIR "${SC_JASZCZURHAL_DIR}/src")
# hal/core/hal_status.h and hal_array.h include jhbase headers.
include("${SC_JASZCZURHAL_DIR}/cmake/jh_jhbase.cmake")
jh_jhbase_include_dir(SC_JHBASE_INCLUDE_DIR)
set(JHBASE_HOST ON)
jh_add_jhbase()
set(SC_JASZCZURHAL_INCLUDE_DIRS "${SC_JASZCZURHAL_INCLUDE_DIR}" "${SC_JHBASE_INCLUDE_DIR}")
set(
    SC_JASZCZURHAL_SERIAL_FRAME_HEADER
    "${SC_JASZCZURHAL_INCLUDE_DIR}/hal/serial/hal_serial_frame.h"
)

if(NOT EXISTS "${SC_JASZCZURHAL_SERIAL_FRAME_HEADER}")
    message(FATAL_ERROR
        "JaszczurHAL serial framing header was not found at "
        "'${SC_JASZCZURHAL_SERIAL_FRAME_HEADER}'. Set "
        "SC_JASZCZURHAL_DIR to the JaszczurHAL repository root."
    )
endif()

# SerialConfigurator consumes the shared JaszczurHAL headers and sources
# directly. Keep this guard so none of the removed host-side copies (frame
# codec, SHA-256/HMAC, no-op crypto backend) can silently return as a second
# implementation.
foreach(_SC_LOCAL_COPY IN ITEMS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/core/sc_frame.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/core/sc_frame.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/core/sc_sha256.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/core/sc_crypto_none.c")
    if(EXISTS "${_SC_LOCAL_COPY}")
        message(FATAL_ERROR
            "Local implementation '${_SC_LOCAL_COPY}' must not exist. "
            "SerialConfigurator uses the JaszczurHAL sources from "
            "SC_JASZCZURHAL_DIR directly."
        )
    endif()
endforeach()
unset(_SC_LOCAL_COPY)

# JaszczurHAL is the only crypto backend. Base64, MD5, SHA-256/HMAC-SHA256,
# ChaCha20-Poly1305, the authentication key derivation shared with the
# firmware and the hex field decoder come from the HAL sources below (the
# SHA-256 core from jhbase, which HAL builds the same way),
# compiled into serial_configurator_core. hal_crypto is opt-in via
# HAL_ENABLE_CRYPTO, so the flag is a PUBLIC definition of the core library.
set(SC_JASZCZURHAL_SECURITY_DIR "${SC_JASZCZURHAL_DIR}/src/hal/security")
set(SC_JASZCZURHAL_SOURCES
    "${SC_JASZCZURHAL_DIR}/src/hal/core/hal_text.cpp"
    "${SC_JASZCZURHAL_SECURITY_DIR}/hal_crypto.cpp"
    "${SC_JASZCZURHAL_SECURITY_DIR}/hal_sc_auth.cpp"
    "${SC_JASZCZURHAL_SECURITY_DIR}/jh_secure_random.cpp"
    "${SC_JASZCZURHAL_DIR}/src/hal/network/wireguard/core/crypto/chacha20.c"
    "${SC_JASZCZURHAL_DIR}/src/hal/network/wireguard/core/crypto/chacha20poly1305.c"
    "${SC_JASZCZURHAL_DIR}/src/hal/network/wireguard/core/crypto/crypto.c"
    "${SC_JASZCZURHAL_DIR}/src/hal/network/wireguard/core/crypto/poly1305-donna.c"
)
foreach(_SC_HAL_FILE IN LISTS SC_JASZCZURHAL_SOURCES
        ITEMS "${SC_JASZCZURHAL_SECURITY_DIR}/hal_crypto.h"
              "${SC_JASZCZURHAL_SECURITY_DIR}/hal_sc_auth.h")
    if(NOT EXISTS "${_SC_HAL_FILE}")
        message(FATAL_ERROR
            "JaszczurHAL crypto source '${_SC_HAL_FILE}' was not found. "
            "Set SC_JASZCZURHAL_DIR to the JaszczurHAL repository root."
        )
    endif()
endforeach()
unset(_SC_HAL_FILE)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 IMPORTED_TARGET gtk4)
if(NOT GTK4_FOUND)
    message(STATUS
        "gtk4 not found via pkg-config; skipping the GUI executable. "
        "Core library, CLI, and CTest targets still build. Install "
        "libgtk-4-dev (or your distro equivalent) to build the GUI shell."
    )
endif()

# Phase 8.7 - libshumate map widget used by the optional Map tab. The
# Map tab degrades to a "feature unavailable" placeholder when shumate
# is missing so the rest of the GUI still builds on minimal hosts.
pkg_check_modules(SHUMATE IMPORTED_TARGET shumate-1.0)
if(NOT SHUMATE_FOUND)
    message(STATUS
        "shumate-1.0 not found via pkg-config; the Map tab will show a "
        "placeholder instead of a live map. Install libshumate-dev "
        "(or your distro equivalent) to enable the GPS map view."
    )
endif()

set(FIESTA_COMMON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../common")
add_subdirectory("${FIESTA_COMMON_DIR}/firmware_manifest" firmware_manifest)
set(FIESTA_SC_DEFINITIONS_DIR "${FIESTA_COMMON_DIR}/scDefinitions")

# R1.1: Single-source-of-truth library for the SC wire vocabulary plus the
# generic descriptor-driven SC reply machinery. Shared by host (SC core,
# CLI, host tests starting in R1.3) and firmware modules (ECU/Clocks/
# Other firmware modules use the same shared helpers).
#
# This library remains JaszczurHAL-free: sc_param_handlers.c includes only the
# HAL-free sc_protocol.h. The HAL-bound fiesta_default_vocabulary lives in
# sc_session_vocabulary.h, which firmware modules include directly via the
# shared firmware path. SerialConfigurator's core consumes JaszczurHAL framing
# separately below.
add_library(fiesta_sc_definitions STATIC
    "${FIESTA_SC_DEFINITIONS_DIR}/sc_param_handlers.c"
)
target_include_directories(fiesta_sc_definitions
    PUBLIC
        "${FIESTA_SC_DEFINITIONS_DIR}"
)

add_library(serial_configurator_core STATIC
    src/core/sc_auth.c
    src/core/sc_core.c
    src/core/sc_crypto_jaszczurhal.cpp
    src/core/sc_flash.c
    src/core/sc_gps.c
    src/core/sc_tests.c
    src/core/sc_text.c
    src/core/sc_time.c
    src/core/sc_transport.c
    src/core/sc_vp37_cal.c
    ${SC_JASZCZURHAL_SOURCES}
)

target_include_directories(serial_configurator_core
    PUBLIC
        ${SC_JASZCZURHAL_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/core
)

# R1.3: SC core / CLI / transport adopt SSOT defines from sc_protocol.h
# (no more inline "SC_GET_META" / "SC_OK" string literals). The link
# also exposes sc_protocol.h on the include path of every target that
# links serial_configurator_core, since fiesta_sc_definitions PUBLIC
# includes its header dir.
target_link_libraries(serial_configurator_core
    PUBLIC
        fiesta_sc_definitions
        fiesta_firmware_manifest
    PRIVATE
        jb::host
        Threads::Threads
)

target_compile_definitions(serial_configurator_core
    PUBLIC
        HAL_ENABLE_CRYPTO
)

if(GTK4_FOUND)
    add_executable(serial-configurator
        src/ui/sc_app.c
        src/ui/sc_detection.c
        src/ui/sc_flash_paths.c
        src/ui/sc_flash_tab.c
        src/ui/sc_generic_gfx_helper.c
        src/ui/sc_i18n.c
        src/ui/sc_map_tab.c
        src/ui/sc_module_details.c
        src/ui/sc_modules_view.c
        src/ui/sc_progressbar.c
        src/ui/sc_tests_tab.c
        src/ui/sc_values_tab.c
        src/ui/sc_vp37_cal_tab.c
        src/ui/main.c
    )

    target_link_libraries(serial-configurator
        PRIVATE
            serial_configurator_core
            PkgConfig::GTK4
    )

    if(SHUMATE_FOUND)
        target_compile_definitions(serial-configurator
            PRIVATE
                SC_HAVE_SHUMATE=1
        )
        target_link_libraries(serial-configurator
            PRIVATE
                PkgConfig::SHUMATE
        )
    endif()

    install(TARGETS serial-configurator
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )

    install(FILES packaging/serial-configurator.desktop
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications
    )

    install(FILES scripts/icon.png
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/pixmaps
        RENAME serial-configurator.png
    )
endif()

add_executable(serial-configurator-cli
    src/cli/sc_cli_commands.c
    src/cli/sc_cli_main.c
    src/cli/sc_cli_output.c
    src/cli/sc_cli_selectors.c
)

target_link_libraries(serial-configurator-cli
    PRIVATE
        serial_configurator_core
)

install(TARGETS serial-configurator-cli
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(FILES README.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR}
)

set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGE_NAME "serial-configurator")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Fiesta Serial Configurator desktop application and CLI"
)
set(CPACK_PACKAGE_VENDOR "Fiesta")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_CONTACT "Fiesta maintainers")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Fiesta maintainers")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)

include(CTest)

if(BUILD_TESTING)
    add_executable(serial-configurator-core-tests
        tests/test_sc_core_smoke.c
    )

    add_executable(serial-configurator-core-api-tests
        tests/test_sc_core_api_contract.c
    )

    add_executable(serial-configurator-core-protocol-tests
        tests/test_sc_core_protocol_readonly.c
    )

    add_executable(serial-configurator-crypto-tests
        tests/test_sc_crypto_bridge.c
    )

    add_executable(serial-configurator-frame-tests
        tests/test_sc_frame.c
    )

    add_executable(serial-configurator-auth-tests
        tests/test_sc_auth.c
    )

    add_executable(serial-configurator-manifest-tests
        tests/test_sc_manifest.c
    )

    add_executable(serial-configurator-phase5-tests
        tests/test_sc_phase5.c
        tests/sc_test_transport.c
    )

    add_executable(serial-configurator-phase8-host-tests
        tests/test_sc_phase8_host.c
        tests/sc_test_transport.c
    )

    add_executable(serial-configurator-transport-timeout-tests
        tests/test_sc_transport_timeout.c
    )

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(serial-configurator-transport-pty-tests
            tests/test_sc_transport_pty.c)
        target_compile_definitions(serial-configurator-transport-pty-tests
            PRIVATE _XOPEN_SOURCE=700)
        target_link_libraries(serial-configurator-transport-pty-tests
            PRIVATE serial_configurator_core)
        add_test(NAME serial-configurator-transport-pty-tests
            COMMAND serial-configurator-transport-pty-tests)
        set_tests_properties(serial-configurator-transport-pty-tests
            PROPERTIES TIMEOUT 12)
    endif()

    add_executable(serial-configurator-cli-selectors-tests
        tests/test_sc_cli_selectors.c
        src/cli/sc_cli_selectors.c
    )

    add_executable(serial-configurator-i18n-tests
        tests/test_sc_i18n.c
    )

    add_executable(serial-configurator-flash-tests
        tests/test_sc_flash.c
    )

    add_executable(serial-configurator-flash-paths-tests
        tests/test_sc_flash_paths.c
    )

    add_executable(serial-configurator-sc-param-tests
        tests/test_sc_param.c
    )
    target_link_libraries(serial-configurator-sc-param-tests
        PRIVATE
            fiesta_sc_definitions
    )

    add_executable(serial-configurator-sc-gps-tests
        tests/test_sc_gps.c
    )
    target_link_libraries(serial-configurator-sc-gps-tests
        PRIVATE
            serial_configurator_core
    )

    add_executable(serial-configurator-sc-tests-tests
        tests/test_sc_tests.c
        tests/sc_mock_ecu.c
        tests/sc_test_transport.c
    )
    target_include_directories(serial-configurator-sc-tests-tests
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/tests
    )
    target_link_libraries(serial-configurator-sc-tests-tests
        PRIVATE
            serial_configurator_core
    )

    add_executable(serial-configurator-sc-vp37-cal-tests
        tests/test_sc_vp37_cal.c
        tests/sc_mock_ecu.c
        tests/sc_test_transport.c
    )
    target_include_directories(serial-configurator-sc-vp37-cal-tests
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/tests
    )
    target_link_libraries(serial-configurator-sc-vp37-cal-tests
        PRIVATE
            serial_configurator_core
    )

    # Phase 6.3 - BOOTSEL drive watcher. Uses pthread for the
    # mid-test mkdir worker and the public sc_flash API from
    # serial_configurator_core.
    add_executable(serial-configurator-flash-bootsel-tests
        tests/test_sc_flash_bootsel.c
    )
    target_link_libraries(serial-configurator-flash-bootsel-tests
        PRIVATE
            serial_configurator_core
            Threads::Threads
    )

    # Phase 6.4 - UF2 copy with progress + re-enumeration waiter.
    # Same fixture pattern as bootsel: mkdtemp parent + pthread
    # worker that drops the expected entry mid-test.
    add_executable(serial-configurator-flash-copy-reenum-tests
        tests/test_sc_flash_copy_reenum.c
    )
    target_link_libraries(serial-configurator-flash-copy-reenum-tests
        PRIVATE
            serial_configurator_core
            Threads::Threads
    )

    # Phase 6.5 - end-to-end orchestrator (sc_core_flash). Drives
    # the full pipeline through a mock transport + mkdtemp BOOTSEL /
    # by-id fixtures so every branch is hermetic.
    add_executable(serial-configurator-flash-orchestrator-tests
        tests/test_sc_flash_orchestrator.c
        tests/sc_test_transport.c
    )
    target_link_libraries(serial-configurator-flash-orchestrator-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-core-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-core-api-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-core-protocol-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-crypto-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-frame-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-auth-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-manifest-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-phase5-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-phase8-host-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-transport-timeout-tests
        PRIVATE
            serial_configurator_core
    )

    target_link_libraries(serial-configurator-cli-selectors-tests
        PRIVATE
            serial_configurator_core
    )

    # i18n test embeds src/ui/sc_i18n.c by #include - it is pure C with no
    # GTK or core deps, so the test target stands alone (linkable on
    # hosts that lack libgtk-4-dev).
    target_include_directories(serial-configurator-i18n-tests
        PRIVATE
            ${SC_JASZCZURHAL_INCLUDE_DIRS}
            ${CMAKE_CURRENT_SOURCE_DIR}
    )

    target_include_directories(serial-configurator-sc-param-tests
        PRIVATE
            ${SC_JASZCZURHAL_INCLUDE_DIRS}
    )

    target_link_libraries(serial-configurator-flash-tests
        PRIVATE
            serial_configurator_core
    )

    # flash-paths test embeds src/ui/sc_flash_paths.c by #include - it
    # is pure C with no GTK dependency, so the test target stands alone
    # exactly like the i18n tests do.
    target_link_libraries(serial-configurator-flash-paths-tests
        PRIVATE
            serial_configurator_core
    )
    target_include_directories(serial-configurator-flash-paths-tests
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}
    )

    # Custom progress-bar widget test - embeds src/ui/sc_progressbar.c
    # by #include. Unlike the i18n test, the widget is GTK-backed
    # (GtkDrawingArea + cairo), so the target only registers when GTK4
    # is available on the host. The gate and CI provide Xvfb when no
    # display is available; live-view tests must execute, never skip.
    if(GTK4_FOUND)
        # Without a usable display the progress-bar and Tests-tab tests exit
        # with this code, which CTest reports as skipped instead of passed.
        set(SC_TEST_SKIPPED 77)
        add_executable(serial-configurator-live-views-tests
            tests/test_sc_live_views.c src/ui/sc_i18n.c)
        target_link_libraries(serial-configurator-live-views-tests PRIVATE
            serial_configurator_core PkgConfig::GTK4)
        target_include_directories(serial-configurator-live-views-tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR})
        add_test(NAME serial-configurator-live-views-tests
            COMMAND serial-configurator-live-views-tests)
        # C and every locale the setup installs for the GUI tests.
        file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/test-locales.txt"
            SC_TEST_LOCALES)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/test-locales.txt")
        foreach(locale IN ITEMS C ${SC_TEST_LOCALES})
            add_test(NAME serial-configurator-live-views-${locale}-tests
                COMMAND $<TARGET_FILE:serial-configurator-live-views-tests>)
            set_tests_properties(serial-configurator-live-views-${locale}-tests
                PROPERTIES ENVIRONMENT "LC_ALL=${locale}")
        endforeach()

        add_executable(serial-configurator-progressbar-tests
            tests/test_sc_progressbar.c
        )
        target_link_libraries(serial-configurator-progressbar-tests
            PRIVATE
                serial_configurator_core
                PkgConfig::GTK4
        )
        target_include_directories(serial-configurator-progressbar-tests
            PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}
        )

        add_test(
            NAME serial-configurator-progressbar-tests
            COMMAND serial-configurator-progressbar-tests
        )
        target_compile_definitions(serial-configurator-progressbar-tests
            PRIVATE SC_TEST_SKIPPED=${SC_TEST_SKIPPED})
        set_tests_properties(serial-configurator-progressbar-tests
            PROPERTIES SKIP_RETURN_CODE ${SC_TEST_SKIPPED})

        # Tests sub-tab of the ECU page against the mock ECU; embeds
        # src/ui/sc_tests_tab.c by #include and reports a skip without a
        # display.
        add_executable(serial-configurator-tests-tab-tests
            tests/test_sc_tests_tab.c
            tests/sc_mock_ecu.c
            src/ui/sc_i18n.c
        )
        target_link_libraries(serial-configurator-tests-tab-tests
            PRIVATE
                serial_configurator_core
                PkgConfig::GTK4
        )
        target_include_directories(serial-configurator-tests-tab-tests
            PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests
        )
        add_test(
            NAME serial-configurator-tests-tab-tests
            COMMAND serial-configurator-tests-tab-tests
        )
        target_compile_definitions(serial-configurator-tests-tab-tests
            PRIVATE SC_TEST_SKIPPED=${SC_TEST_SKIPPED})
        set_tests_properties(serial-configurator-tests-tab-tests
            PROPERTIES SKIP_RETURN_CODE ${SC_TEST_SKIPPED})

        # VP37 calibration sub-tab of the ECU page against the mock ECU;
        # embeds src/ui/sc_vp37_cal_tab.c by #include and reports a skip
        # without a display.
        add_executable(serial-configurator-vp37-cal-tab-tests
            tests/test_sc_vp37_cal_tab.c
            tests/sc_mock_ecu.c
            src/ui/sc_i18n.c
        )
        target_link_libraries(serial-configurator-vp37-cal-tab-tests
            PRIVATE
                serial_configurator_core
                PkgConfig::GTK4
        )
        target_include_directories(serial-configurator-vp37-cal-tab-tests
            PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests
        )
        add_test(
            NAME serial-configurator-vp37-cal-tab-tests
            COMMAND serial-configurator-vp37-cal-tab-tests
        )
        target_compile_definitions(serial-configurator-vp37-cal-tab-tests
            PRIVATE SC_TEST_SKIPPED=${SC_TEST_SKIPPED})
        set_tests_properties(serial-configurator-vp37-cal-tab-tests
            PROPERTIES SKIP_RETURN_CODE ${SC_TEST_SKIPPED})
    endif()

    add_test(
        NAME serial-configurator-core-tests
        COMMAND serial-configurator-core-tests
    )

    add_test(
        NAME serial-configurator-core-api-tests
        COMMAND serial-configurator-core-api-tests
    )

    add_test(
        NAME serial-configurator-core-protocol-tests
        COMMAND serial-configurator-core-protocol-tests
    )

    add_test(
        NAME serial-configurator-crypto-tests
        COMMAND serial-configurator-crypto-tests
    )

    add_test(
        NAME serial-configurator-frame-tests
        COMMAND serial-configurator-frame-tests
    )

    add_test(
        NAME serial-configurator-auth-tests
        COMMAND serial-configurator-auth-tests
    )

    add_test(
        NAME serial-configurator-manifest-tests
        COMMAND serial-configurator-manifest-tests
    )

    add_test(
        NAME serial-configurator-phase5-tests
        COMMAND serial-configurator-phase5-tests
    )

    add_test(
        NAME serial-configurator-phase8-host-tests
        COMMAND serial-configurator-phase8-host-tests
    )

    add_test(
        NAME serial-configurator-transport-timeout-tests
        COMMAND serial-configurator-transport-timeout-tests
    )

    add_test(
        NAME serial-configurator-cli-selectors-tests
        COMMAND serial-configurator-cli-selectors-tests
    )

    add_test(
        NAME serial-configurator-i18n-tests
        COMMAND serial-configurator-i18n-tests
    )

    add_test(
        NAME serial-configurator-flash-tests
        COMMAND serial-configurator-flash-tests
    )

    add_test(
        NAME serial-configurator-flash-paths-tests
        COMMAND serial-configurator-flash-paths-tests
    )

    add_test(
        NAME serial-configurator-sc-param-tests
        COMMAND serial-configurator-sc-param-tests
    )

    add_test(
        NAME serial-configurator-sc-gps-tests
        COMMAND serial-configurator-sc-gps-tests
    )

    add_test(
        NAME serial-configurator-sc-tests-tests
        COMMAND serial-configurator-sc-tests-tests
    )

    add_test(
        NAME serial-configurator-sc-vp37-cal-tests
        COMMAND serial-configurator-sc-vp37-cal-tests
    )

    add_test(
        NAME serial-configurator-flash-bootsel-tests
        COMMAND serial-configurator-flash-bootsel-tests
    )

    add_test(
        NAME serial-configurator-flash-copy-reenum-tests
        COMMAND serial-configurator-flash-copy-reenum-tests
    )

    add_test(
        NAME serial-configurator-flash-orchestrator-tests
        COMMAND serial-configurator-flash-orchestrator-tests
    )

    if(MEMORYCHECK_COMMAND)
        add_test(NAME serial-configurator-memcheck-report-tests
            COMMAND ${CMAKE_COMMAND}
                "-DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/../.."
                "-DOUTPUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/memcheck-report-test"
                "-DC_COMPILER=${CMAKE_C_COMPILER}"
                "-DGENERATOR=${CMAKE_GENERATOR}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/check_memcheck_reports.cmake")
    endif()
endif()

# Optional analysis helpers kept outside the default build.
fiesta_add_host_analysis_targets(SerialConfigurator SERIALCONFIGURATOR
    CLANG_TIDY_FILES "(^.*/src/SerialConfigurator/(src|tests)/.*\\.(c|cpp)$)|(^.*/src/common/(scDefinitions|firmware_manifest)/.*\\.c$)")

include(CPack)
