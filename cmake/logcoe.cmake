function(datacoe_fetch_logcoe)
    if(NOT DATACOE_USE_LOGCOE)
        message(STATUS "[datacoe] logcoe disabled")
        message(STATUS "[datacoe] To enable: \"set(DATACOE_USE_LOGCOE ON)\" before fetching datacoe")
        set(DATACOE_USE_LOGCOE 0 PARENT_SCOPE)
        return()
    endif()

    message(STATUS "[datacoe] Using logcoe for logging")
    message(STATUS "[datacoe] To disable: \"set(DATACOE_USE_LOGCOE OFF)\" before fetching datacoe")
    set(DATACOE_USE_LOGCOE 1 PARENT_SCOPE)

    if(TARGET logcoe)
        message(STATUS "[datacoe] logcoe already available, skipping fetch")
        return()
    endif()

    message(STATUS "[datacoe] Fetching logcoe from source...")

    FetchContent_Declare(
        logcoe
        GIT_REPOSITORY https://github.com/nircoe/logcoe.git
        GIT_TAG v0.1.1
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(logcoe)
    datacoe_ignore_external_warnings(logcoe)
endfunction()
