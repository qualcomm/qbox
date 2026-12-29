macro(gs_add_test test)
    add_executable(${test} ${test}.cc)
    # libzip is only a private dependency of qbox-common, the archive of the test is built here
    target_link_libraries(${test} PRIVATE gtest gmock gs_memory router reg_router qbox-common PkgConfig::LIBZIP)
    add_test(NAME ${test} COMMAND ${test})
    set_tests_properties(${test} PROPERTIES TIMEOUT 30)
endmacro()

gs_add_test(reg_model_maker-tests)
