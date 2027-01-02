enable_testing()

datacoe_ignore_external_warnings(testcoe_headers)

set(test_files
    saveable_tests.cpp
    utils/crypto_tests.cpp
    utils/io_tests.cpp
    utils/log_tests.cpp
    utils/paths_tests.cpp
    utils/task_thread_tests.cpp
    save_load_tests.cpp
    integration_tests.cpp
    error_handling_tests.cpp
    memory_tests.cpp
    performance_tests.cpp
)

if(EMSCRIPTEN)
    add_link_options(-sEXIT_RUNTIME -sALLOW_MEMORY_GROWTH)

    add_executable(datacoe_web_page web/reload_page.cpp)

    target_link_libraries(datacoe_web_page
        PRIVATE
            datacoe
    )

    set_target_properties(datacoe_web_page PROPERTIES SUFFIX .html)
    datacoe_enable_strict_warnings(datacoe_web_page)
else()
    list(APPEND test_files exit_tests.cpp)
endif()

add_executable(datacoe_tests
    ${test_files}
)

target_link_libraries(datacoe_tests
    PRIVATE
        datacoe
        testcoe
        $<$<BOOL:${DATACOE_LOGGING}>:logcoe>
)

target_include_directories(datacoe_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(datacoe_tests PRIVATE DATACOE_TEST_EXE_DIR="$<TARGET_FILE_DIR:datacoe_tests>")

datacoe_enable_strict_warnings(datacoe_tests)
datacoe_enable_static_mingw_runtime(datacoe_tests)

if(MSVC)
    # GTest macros produce symbol names that overflow MSVC's decorated name limit (C4503)
    target_compile_options(datacoe_tests PRIVATE /wd4503)
endif()

add_test(NAME datacoe_tests COMMAND datacoe_tests)

if(NOT EMSCRIPTEN)
    # Run by exit_tests from the folder of the test executable
    add_executable(datacoe_exit_helper exit/exit_helper.cpp)

    target_link_libraries(datacoe_exit_helper
        PRIVATE
            datacoe
    )

    datacoe_enable_strict_warnings(datacoe_exit_helper)
    datacoe_enable_static_mingw_runtime(datacoe_exit_helper)

    add_dependencies(datacoe_tests datacoe_exit_helper)
endif()

option(DATACOE_BUILD_INDIVIDUAL_TESTS "Also build one testcoe executable per test file" OFF)
if(DATACOE_BUILD_INDIVIDUAL_TESTS)
    foreach(test_file ${test_files})
        get_filename_component(test_name ${test_file} NAME_WE)

        add_executable(${test_name} ${test_file})

        target_link_libraries(${test_name}
            PRIVATE
                datacoe
                testcoe
                $<$<BOOL:${DATACOE_LOGGING}>:logcoe>
        )

        target_include_directories(${test_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src)
        target_compile_definitions(${test_name} PRIVATE DATACOE_TEST_EXE_DIR="$<TARGET_FILE_DIR:${test_name}>")

        datacoe_enable_strict_warnings(${test_name})
        datacoe_enable_static_mingw_runtime(${test_name})

        if(MSVC)
            target_compile_options(${test_name} PRIVATE /wd4503)
        endif()

        add_test(NAME ${test_name} COMMAND ${test_name})
    endforeach()

    if(NOT EMSCRIPTEN)
        add_dependencies(exit_tests datacoe_exit_helper)
    endif()
endif()
