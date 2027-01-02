#include <datacoe/utils/log.hpp>
#include <datacoe/utils/logger.hpp>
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
        internal::get_logger().set_log_level(to_logcoe(level));
#endif
    }

    namespace internal
    {
        void log_debug(std::string_view message)
        {
            get_logger().debug(message);
        }

        void log_info(std::string_view message)
        {
            get_logger().info(message);
        }
    } // namespace internal
} // namespace datacoe
