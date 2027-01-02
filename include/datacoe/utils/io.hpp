#pragma once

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
        [[nodiscard]] bool has_file_name(const std::filesystem::path &path);
        [[nodiscard]] std::expected<std::string, error> read_file(const std::filesystem::path &path,
                                                                  std::string_view method);
        [[nodiscard]] std::expected<void, error> write_file(const std::filesystem::path &path,
                                                            const std::string &contents,
                                                            std::string_view method);
        [[nodiscard]] std::expected<void, error> delete_file(const std::filesystem::path &path,
                                                             std::string_view method);

        inline constexpr int MAX_DEPTH = 100;

        [[nodiscard]] bool is_too_deep(std::string_view text);
    } // namespace internal
} // namespace datacoe
