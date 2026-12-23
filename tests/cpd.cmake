foreach(check gate pmd)
    add_test(NAME test_cpd_${check}
        COMMAND "${CMAKE_COMMAND}"
            "-DFIESTA_ROOT=${FIESTA_ROOT}"
            "-DFIESTA_HAL_ROOT=${FIESTA_HAL_ROOT}"
            "-DFIESTA_MODULE_TOOL=${FIESTA_MODULE_TOOL}"
            "-DFIESTA_JH=${FIESTA_JH}"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/test_cpd_${check}"
            "-DCHECK=${check}" -P "${CMAKE_CURRENT_LIST_DIR}/test_cpd_gate.cmake")
    set_tests_properties(test_cpd_${check} PROPERTIES LABELS "test_cpd_gate")
endforeach()
set_tests_properties(test_cpd_pmd PROPERTIES SKIP_REGULAR_EXPRESSION "Skipping PMD fixture:")
