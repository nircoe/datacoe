#pragma once

#include <datacoe_config.hpp>
#include <string_view>

#if DATACOE_LOGGING
    #include <logcoe.hpp>
#endif

namespace datacoe
{
    namespace internal
    {
#if DATACOE_LOGGING
        [[nodiscard]] inline logcoe::logger &get_logger()
        {
            // Never destroyed, saves from global destructors and atexit can still log
            static logcoe::logger &s_logger = *[]()
            {
                auto *created = new logcoe::logger{"datacoe"};
                created->set_log_level(logcoe::log_level::warning);
                return created;
            }();
            return s_logger;
        }
#else
        struct null_logger
        {
            void debug(std::string_view) { }
            void info(std::string_view) { }
            void warning(std::string_view) { }
            void error(std::string_view) { }
        };

        [[nodiscard]] inline null_logger get_logger()
        {
            return {};
        }
#endif
    } // namespace internal
} // namespace datacoe
