add_library(datacoe_headers INTERFACE)
target_include_directories(datacoe_headers
    INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${DATACOE_CONFIG_DIR}
)

target_compile_features(datacoe_headers
    INTERFACE
        cxx_std_23
)

target_link_libraries(datacoe_headers
    INTERFACE
        nlohmann_json::nlohmann_json
        $<$<BOOL:${DATACOE_USE_LOGCOE}>:logcoe>
)
