#pragma once

#include <datacoe/encryption_key.hpp>
#include <datacoe/utils/error.hpp>
#include <expected>
#include <string>
#include <string_view>

namespace datacoe
{
    namespace internal
    {
        [[nodiscard]] bool is_encrypted(std::string_view contents);
        [[nodiscard]] std::expected<std::string, error> encrypt(const std::string &plaintext,
                                                                const encryption_key &key,
                                                                std::string_view method);
        [[nodiscard]] std::expected<std::string, error> decrypt(const std::string &file_contents,
                                                                const encryption_key &key,
                                                                std::string_view method);
    } // namespace internal
} // namespace datacoe
