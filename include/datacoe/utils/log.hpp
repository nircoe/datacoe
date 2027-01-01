#pragma once

#include <string_view>

namespace datacoe
{
    enum class log_level
    {
        debug,
        info,
        warning,
        error,
        none
    };

    void set_log_level(log_level level);

    namespace internal
    {
        void log_debug(std::string_view message);
        void log_info(std::string_view message);
        void log_warning(std::string_view message);
        void log_error(std::string_view message);
    } // namespace internal
} // namespace datacoe
