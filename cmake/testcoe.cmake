function(datacoe_fetch_testcoe)
    if(TARGET testcoe)
        message(STATUS "[datacoe] testcoe already available, skipping fetch")
        return()
    endif()

    message(STATUS "[datacoe] Fetching testcoe from source...")
    message(STATUS "[datacoe] To change: \"set(DATACOE_BUILD_TESTS OFF)\" before fetching datacoe")

    FetchContent_Declare(
        testcoe
        URL https://github.com/nircoe/testcoe/archive/refs/tags/v0.3.0.tar.gz
        URL_HASH SHA256=5dfc2af4a32ffb2fa42413c457523c144bc81c8e5c38ee54235a0d41e2adc692
    )
    FetchContent_MakeAvailable(testcoe)
endfunction()
