# The production clock uses one of two RTC chips. Give each harness its own
# resolved board so that the test definition and generated features agree.
include("${FIESTA_HAL_ROOT}/cmake/jh_hardware_config.cmake")

function(fiesta_clock_binary name)
    set(module "${FIESTA_ROOT}/src/Fiesta_clock")
    set(hal "${FIESTA_HAL_ROOT}/src/hal")
    set(work "${CMAKE_CURRENT_BINARY_DIR}/.build/${name}")
    set(config "${work}/config")
    set(output "${work}/hardware")
    configure_file("${module}/hal_project_config.h" "${config}/hal_project_config.h" COPYONLY)
    set(defines)
    if(name STREQUAL "clock_display")
        # Set pull modes only on this private copy. The harness observes the
        # GPIO configuration chosen by the production app_start().
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${module}/device_tree.json")
        file(READ "${module}/device_tree.json" tree)
        set(nodes buttonHour buttonMinute buttonSet ignition)
        set(pulls none down up down)
        foreach(node pull IN ZIP_LISTS nodes pulls)
            string(JSON tree SET "${tree}" nodes "${node}" properties pull "\"${pull}\"")
        endforeach()
        file(CONFIGURE OUTPUT "${config}/device_tree.json" CONTENT "${tree}\n" @ONLY)
        add_executable(${name}
            "${module}/display.c" "${module}/clock_font.c" "${module}/main.c"
            "${module}/clockPart.c" "${module}/tempPart.c" "${module}/voltPart.c"
            "${module}/utils.c" "${hal}/display/hal_display.cpp"
            "${hal}/display/drivers/hal_display.cpp" "${hal}/display/drivers/ssd1306_driver.cpp"
            "${hal}/display/drivers/jh_gfx.cpp" "${hal}/time/jh_calendar.c"
            "${module}/tests/test_display.cpp")
    else()
        configure_file("${module}/device_tree.json" "${config}/device_tree.json" COPYONLY)
        if(name STREQUAL "clock_time_pcf8563")
            set(defines RTC_pcf8563)
        endif()
        add_executable(${name}
            "${module}/RTC.c" "${module}/clockTime.c" "${module}/rtcSync.c"
            "${module}/can.c" "${module}/config.c" "${module}/clockPart.c"
            "${module}/ds18b20.c" "${module}/utils.c"
            "${FIESTA_ROOT}/src/common/scDefinitions/sc_param_handlers.c"
            "${hal}/rtc/hal_rtc.cpp" "${hal}/rtc/jh_rtc_i2c_provider.cpp"
            "${hal}/impl/rp2040/jh_rp_rtc_provider.cpp" "${hal}/rtc/pcf8563/pcf8563.cpp"
            "${hal}/rtc/ds3231/ds3231.cpp" "${hal}/time/hal_time.cpp"
            "${hal}/time/jh_calendar.c" "${module}/tests/test_time.cpp")
    endif()

    jh_generate_hardware_config(ROOT "${FIESTA_HAL_ROOT}" CONFIG_DIR "${config}"
        OUTPUT_ROOT "${work}" OUTPUT_DIR "${output}" DEFINES ${defines})
    set_target_properties(${name} PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS ON
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    # Both C++ harnesses rely on assert(), including calls inside assert().
    target_compile_options(${name} PRIVATE -UNDEBUG -Wall -Wextra -Werror
        -ffunction-sections -fdata-sections)
    target_compile_definitions(${name} PRIVATE HAL_TARGET_RP2040=1 "${JH_HARDWARE_DEFINITION}" ${defines})
    target_include_directories(${name} PRIVATE "${FIESTA_HAL_ROOT}/tests" "${output}"
        "${module}" "${FIESTA_HAL_ROOT}/src" "${FIESTA_HAL_ROOT}/third_party/jhbase/include")
    target_link_options(${name} PRIVATE -Wl,--gc-sections)
endfunction()

fiesta_clock_binary(clock_display)
foreach(scenario IN ITEMS text power app prompt recover weekday dates unchanged refresh pace greeting repeat)
    add_test(NAME "clock_display_${scenario}" COMMAND clock_display "${scenario}")
    set_tests_properties("clock_display_${scenario}" PROPERTIES TIMEOUT 120)
endforeach()

add_executable(clock_glyph_bytes "${CMAKE_CURRENT_LIST_DIR}/clock_glyph_bytes.c")
target_compile_features(clock_glyph_bytes PRIVATE c_std_11)
target_compile_options(clock_glyph_bytes PRIVATE -Wall -Wextra -Werror)
add_test(NAME clock_display_glyphs COMMAND "${CMAKE_COMMAND}"
    "-DPROGRAM=$<TARGET_FILE:clock_display>" "-DDECODER=$<TARGET_FILE:clock_glyph_bytes>"
    "-DMODULE=${FIESTA_ROOT}/src/Fiesta_clock" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/.build/clock_display"
    -P "${CMAKE_CURRENT_LIST_DIR}/clock_check.cmake")
set_tests_properties(clock_display_glyphs PROPERTIES TIMEOUT 30)
add_test(NAME clock_display_no_local_driver COMMAND "${CMAKE_COMMAND}"
    "-DMODULE=${FIESTA_ROOT}/src/Fiesta_clock" -P "${CMAKE_CURRENT_LIST_DIR}/clock_check.cmake")

foreach(rtc IN ITEMS ds3231 pcf8563)
    fiesta_clock_binary("clock_time_${rtc}")
    foreach(scenario IN ITEMS local marker transition rtc_frame sync_first sync_legacy
            sync_correction sync_errors sync_rejects sc sc_fresh_rtc buttons air_temp air_temp_missing)
        add_test(NAME "clock_time_${rtc}_${scenario}" COMMAND "${CMAKE_COMMAND}"
            "-DPROGRAM=$<TARGET_FILE:clock_time_${rtc}>" "-DSCENARIO=${scenario}"
            -P "${CMAKE_CURRENT_LIST_DIR}/clock_check.cmake")
        set_tests_properties("clock_time_${rtc}_${scenario}" PROPERTIES TIMEOUT 120)
    endforeach()
endforeach()
