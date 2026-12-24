#pragma once

// Not public API, can change without notice.

#include <cstdint>
#include <span>

namespace datacoe
{
    namespace internal
    {
        // Secure random bytes from the OS. The OS call takes at most 256 bytes at a time.
        [[nodiscard]] bool random_bytes(std::span<std::uint8_t> out);
    } // namespace internal
} // namespace datacoe
