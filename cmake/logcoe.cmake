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
        URL https://github.com/nircoe/logcoe/archive/refs/tags/v0.2.0.tar.gz
        URL_HASH SHA256=9e4056ba2c24ddb7a28ff3fd70e3a93e00649171f558306c7def98c89b8a939a
    )
    FetchContent_MakeAvailable(logcoe)
    datacoe_ignore_external_warnings(logcoe)
endfunction()
