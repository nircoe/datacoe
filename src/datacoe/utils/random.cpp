#include <datacoe/utils/fail_point.hpp>
#include <datacoe/utils/random.hpp>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    // bcrypt.h needs the types from windows.h, so it has to come second
    #include <bcrypt.h>
#else
    // macOS declares getentropy in sys/random.h, musl in unistd.h
    #include <sys/random.h>
    #include <unistd.h>
#endif

namespace datacoe
{
    namespace internal
    {
        bool random_bytes(std::span<std::uint8_t> out)
        {
            if (should_fail(fail_point::random_bytes)) return false;

#if defined(_WIN32)
            return BCRYPT_SUCCESS(
                BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
#else
            return getentropy(out.data(), out.size()) == 0;
#endif
        }
    } // namespace internal
} // namespace datacoe
