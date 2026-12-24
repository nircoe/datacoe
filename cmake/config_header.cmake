function(datacoe_generate_config_header)
    set(DATACOE_CONFIG_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/config")
    set(DATACOE_CONFIG_DIR ${DATACOE_CONFIG_DIR} PARENT_SCOPE)

    # The header pastes the value as is, and #if ON is false
    if(DATACOE_ENCRYPTION)
        set(DATACOE_ENCRYPTION 1)
    else()
        set(DATACOE_ENCRYPTION 0)
    endif()

    if(DATACOE_BUILD_TESTS)
        set(DATACOE_FAIL_POINTS 1)
    else()
        set(DATACOE_FAIL_POINTS 0)
    endif()

    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/cmake/datacoe_config.hpp.in
        ${DATACOE_CONFIG_DIR}/datacoe_config.hpp
        @ONLY
    )
endfunction()
