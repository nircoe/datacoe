#pragma once

#include <string>

namespace datacoe
{
    enum class error_code
    {
        decryption_failure,
        deserialization_failure,
        encryption_failure,
        encryption_mismatch,
        file_not_found,
        file_read_failure,
        file_write_failure,
        invalid_argument,
        parse_failure,
        path_resolution_failure,
        serialization_failure,
        unsupported_platform
    };

    struct error
    {
        error_code code;
        std::string message;
    };

    namespace internal
    {
        [[nodiscard]] error make_error(error_code code, std::string message);
    } // namespace internal
} // namespace datacoe
