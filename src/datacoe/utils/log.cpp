#include <datacoe/utils/log.hpp>
#include <datacoe_config.hpp>
#include <utility>

#if DATACOE_LOGGING
    #include <logcoe.hpp>
#endif

namespace datacoe
{
#if DATACOE_LOGGING
    namespace
    {
        // Never destroyed, saves from global destructors and atexit can still log
        logcoe::logger &datacoe_logger()
        {
            static logcoe::logger &s_logger = *[]()
            {
                auto *created = new logcoe::logger{"datacoe"};
                created->set_log_level(logcoe::log_level::warning);
                return created;
            }();
            return s_logger;
        }

        constexpr logcoe::log_level to_logcoe(log_level level)
        {
            switch (level)
            {
                using enum log_level;
                case debug:
                    return logcoe::log_level::debug;
                case info:
                    return logcoe::log_level::info;
                case warning:
                    return logcoe::log_level::warning;
                case error:
                    return logcoe::log_level::error;
                case none:
                    return logcoe::log_level::none;
            }
            std::unreachable();
        }
    } // namespace
#endif

    void set_log_level([[maybe_unused]] log_level level)
    {
#if DATACOE_LOGGING
        datacoe_logger().set_log_level(to_logcoe(level));
#endif
    }

    namespace internal
    {
        void log_debug([[maybe_unused]] std::string_view message)
        {
#if DATACOE_LOGGING
            datacoe_logger().debug(message);
#endif
        }

        void log_info([[maybe_unused]] std::string_view message)
        {
#if DATACOE_LOGGING
            datacoe_logger().info(message);
#endif
        }

        void log_warning([[maybe_unused]] std::string_view message)
        {
#if DATACOE_LOGGING
            datacoe_logger().warning(message);
#endif
        }

        void log_error([[maybe_unused]] std::string_view message)
        {
#if DATACOE_LOGGING
            datacoe_logger().error(message);
#endif
        }
    } // namespace internal
} // namespace datacoe
