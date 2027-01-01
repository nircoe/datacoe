#include <datacoe/utils/error.hpp>
#include <datacoe/utils/log.hpp>
#include <format>
#include <string>
#include <utility>

namespace datacoe
{
    namespace internal
    {
        error make_error(error_code code, std::string message)
        {
            // A missing save is the normal first launch, so it's not logged as an error
            if (code == error_code::file_not_found)
                log_debug(std::format("{} (can be just a first launch, may not be a real error)", message));
            else
                log_error(message);

            return error{code, std::move(message)};
        }
    } // namespace internal
} // namespace datacoe
