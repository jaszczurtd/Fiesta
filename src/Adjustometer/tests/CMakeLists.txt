function(add_adj_test NAME)
    add_executable(${NAME} ${NAME}.cpp)
    target_link_libraries(${NAME} PRIVATE adj_mock)
    add_test(NAME ${NAME} COMMAND ${NAME})
endfunction()

# Tests written in C; the scan fixture reaches the C++ mock for them.
function(add_adj_c_test NAME)
    add_executable(${NAME} ${NAME}.c adj_scan_fixture.cpp
        ../../common/tests/hal_mock_c_bridge.cpp)
    target_link_libraries(${NAME} PRIVATE adj_mock)
    add_test(NAME ${NAME} COMMAND ${NAME})
endfunction()

add_adj_c_test(test_sensors)
add_adj_c_test(test_ratio)
add_executable(test_led test_led.cpp adj_scan_fixture.cpp)
target_link_libraries(test_led PRIVATE adj_mock)
add_test(NAME test_led COMMAND test_led)
add_adj_test(test_telemetry)
add_executable(test_fuel_temperature test_fuel_temperature.c
    ../../common/tests/hal_mock_c_bridge.cpp)
target_link_libraries(test_fuel_temperature PRIVATE adj_mock)
add_test(NAME test_fuel_temperature COMMAND test_fuel_temperature)
