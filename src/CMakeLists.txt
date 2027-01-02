add_library(datacoe
    datacoe/utils/crypto.cpp
    datacoe/utils/error.cpp
    datacoe/utils/io.cpp
    datacoe/utils/log.cpp
    datacoe/utils/paths.cpp
    datacoe/utils/random.cpp
    datacoe/utils/task_thread.cpp
    datacoe/utils/work_queue.cpp
)

# Private headers, such as datacoe/utils/logger.hpp
target_include_directories(datacoe
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(datacoe
    PRIVATE
        Threads::Threads
        $<$<BOOL:${DATACOE_ENCRYPTION}>:datacoe_monocypher>
        $<$<BOOL:${DATACOE_LOGGING}>:logcoe>
        "$<$<PLATFORM_ID:Windows>:shell32;ole32;uuid;bcrypt>"
    PUBLIC
        datacoe_headers
)

datacoe_enable_strict_warnings(datacoe)

if(MINGW)
    target_link_options(datacoe INTERFACE -static-libgcc -static-libstdc++ -static)
endif()

if(EMSCRIPTEN)
    set(datacoe_web_storage ${CMAKE_CURRENT_SOURCE_DIR}/datacoe/utils/web_storage.js)
    target_link_options(datacoe INTERFACE "SHELL:--js-library \"${datacoe_web_storage}\"")
    set_property(TARGET datacoe APPEND PROPERTY INTERFACE_LINK_DEPENDS ${datacoe_web_storage})
endif()
