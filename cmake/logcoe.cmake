function(datacoe_fetch_logcoe)
    if(NOT DATACOE_LOGGING)
        message(STATUS "[datacoe] logcoe disabled")
        message(STATUS "[datacoe] To enable: \"set(DATACOE_LOGGING ON)\" before fetching datacoe")
        return()
    endif()

    message(STATUS "[datacoe] Using logcoe for logging")
    message(STATUS "[datacoe] To disable: \"set(DATACOE_LOGGING OFF)\" before fetching datacoe")

    if(TARGET logcoe)
        message(STATUS "[datacoe] logcoe already available, skipping fetch")
        return()
    endif()

    message(STATUS "[datacoe] Fetching logcoe from source...")

    FetchContent_Declare(
        logcoe
        URL https://github.com/nircoe/logcoe/archive/refs/tags/v0.1.1.tar.gz
        URL_HASH SHA256=03401971fa4f0dc23a2d4f780eaa89844da62206e5d0e27f6c89ceb31208e200
    )
    FetchContent_MakeAvailable(logcoe)
    datacoe_ignore_external_warnings(logcoe)
endfunction()
