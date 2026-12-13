add_library(fiesta_firmware_manifest STATIC sc_manifest.c)
target_include_directories(fiesta_firmware_manifest PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(fiesta_firmware_manifest PUBLIC jb::host)
set_target_properties(fiesta_firmware_manifest PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
jb_warnings(fiesta_firmware_manifest)
