add_library(datacoe
    datacoe/utils/error.cpp
    datacoe/utils/io.cpp
    datacoe/utils/paths.cpp
)

target_link_libraries(datacoe
    PRIVATE
        $<$<BOOL:${DATACOE_ENABLE_ENCRYPTION}>:cryptopp>
        "$<$<PLATFORM_ID:Windows>:shell32;ole32;uuid>"
    PUBLIC
        datacoe_headers
)

datacoe_enable_strict_warnings(datacoe)

if(MINGW)
    target_link_options(datacoe INTERFACE -static-libgcc -static-libstdc++ -static)
endif()
