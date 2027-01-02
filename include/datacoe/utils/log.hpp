#pragma once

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
} // namespace datacoe
