#include <datacoe/utils/error.hpp>
#include <datacoe_config.hpp>
#include <format>
#include <string>
#include <utility>

#if DATACOE_USE_LOGCOE
    #include <logcoe.hpp>
#endif

namespace datacoe
{
    namespace internal
    {
        error make_error(error_code code, std::string message)
        {
            // A missing save is the normal first launch, so it's not logged as an error
            if (code == error_code::file_not_found)
                logcoe::debug(std::format("{} (can be just a first launch, may not be a real error)", message));
            else
                logcoe::error(message);

            return error{code, std::move(message)};
        }
    } // namespace internal
} // namespace datacoe
