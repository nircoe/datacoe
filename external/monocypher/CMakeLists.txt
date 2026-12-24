add_library(monocypher STATIC monocypher.c)

target_include_directories(monocypher
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>
)
