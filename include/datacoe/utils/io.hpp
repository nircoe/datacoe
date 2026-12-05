#pragma once

// Not public API. Included by the save and load templates, can change without notice.

#include <datacoe/utils/error.hpp>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace datacoe
{
    namespace internal
    {
        [[nodiscard]] std::string path_text(const std::filesystem::path &path);
        void log_debug(std::string_view message);
        void log_info(std::string_view message);

        [[nodiscard]] bool is_encrypted(std::string_view contents);
        [[nodiscard]] std::expected<std::string, error> encrypt(const std::string &plaintext);
        [[nodiscard]] std::expected<std::string, error> decrypt(const std::string &file_contents);
        [[nodiscard]] std::expected<std::string, error> read_file(const std::filesystem::path &path);
        [[nodiscard]] std::expected<void, error> write_file(const std::filesystem::path &path,
                                                            const std::string &contents);
    } // namespace internal
} // namespace datacoe
