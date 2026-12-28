#pragma once

// Lets the tests make failures happen that the OS almost never produces.
// Only compiled in when DATACOE_FAIL_POINTS is 1 (tests), otherwise every check is a constant false.

#include <datacoe_config.hpp>
#include <atomic>
#include <stdexcept>
#include <utility>

namespace datacoe
{
    namespace internal
    {
        enum class fail_point
        {
            read_file,
            write_file,
            delete_file,
            path_text,
            remove_temp,
            flush_file,
            flush_folder,
            executable_path,
            home_lookup,
            random_bytes,
            thread_start
        };

#if DATACOE_FAIL_POINTS
        // A bitmask, because save and load run on several threads
        inline std::atomic<unsigned> g_active_fail_points = 0;

        [[nodiscard]] constexpr unsigned fail_point_bit(fail_point point)
        {
            return 1u << std::to_underlying(point);
        }

        inline void set_fail_point(fail_point point, bool active)
        {
            if (active)
                g_active_fail_points.fetch_or(fail_point_bit(point));
            else
                g_active_fail_points.fetch_and(~fail_point_bit(point));
        }

        [[nodiscard]] inline bool should_fail(fail_point point)
        {
            return (g_active_fail_points.load() & fail_point_bit(point)) != 0;
        }

        // Only call it inside a try block that turns the exception into an error
        inline void throw_if_failing(fail_point point)
        {
            if (should_fail(point)) throw std::runtime_error("injected failure");
        }
#else
        [[nodiscard]] constexpr bool should_fail(fail_point) noexcept
        {
            return false;
        }

        constexpr void throw_if_failing(fail_point) noexcept { }
#endif
    } // namespace internal
} // namespace datacoe
