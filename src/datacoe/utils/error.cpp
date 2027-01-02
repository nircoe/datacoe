#include <datacoe/utils/error.hpp>
#include <datacoe/utils/logger.hpp>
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
                get_logger().debug(std::format("{} (can be just a first launch, may not be a real error)", message));
            else
                get_logger().error(message);

            return error{code, std::move(message)};
        }
    } // namespace internal
} // namespace datacoe
