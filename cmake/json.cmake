function(datacoe_fetch_json)
    if(TARGET nlohmann_json::nlohmann_json)
        message(STATUS "[datacoe] nlohmann_json already available, skipping fetch")
        return()
    endif()

    message(STATUS "[datacoe] Fetching json from source...")

    # CMake 3.24 and newer warn about URL downloads without this policy
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()

    FetchContent_Declare(
        json
        URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
        URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
    )
    FetchContent_MakeAvailable(json)
endfunction()
