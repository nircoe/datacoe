add_library(datacoe
    datacoe/utils/crypto.cpp
    datacoe/utils/error.cpp
    datacoe/utils/io.cpp
    datacoe/utils/paths.cpp
    datacoe/utils/random.cpp
    datacoe/utils/task_thread.cpp
    datacoe/utils/work_queue.cpp
)

target_link_libraries(datacoe
    PRIVATE
        Threads::Threads
        $<$<BOOL:${DATACOE_ENCRYPTION}>:datacoe_monocypher>
        "$<$<PLATFORM_ID:Windows>:shell32;ole32;uuid;bcrypt>"
    PUBLIC
        datacoe_headers
)

datacoe_enable_strict_warnings(datacoe)

if(MINGW)
    target_link_options(datacoe INTERFACE -static-libgcc -static-libstdc++ -static)
endif()
