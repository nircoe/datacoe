add_library(datacoe_monocypher STATIC monocypher.c)

target_include_directories(datacoe_monocypher
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>
)

# datacoe can be a shared library, and then this one is linked into it
set_target_properties(datacoe_monocypher PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT MSVC)
    # A game's C++ only flags reach this C file too, and with -Werror the warning about them stops the build
    target_compile_options(datacoe_monocypher PRIVATE -w)
endif()
