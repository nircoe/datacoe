#pragma once

#include <datacoe/utils/error.hpp>
#include <expected>
#include <filesystem>
#include <string_view>

namespace datacoe
{
    [[nodiscard]] std::expected<std::filesystem::path, error> user_data_directory(std::string_view game_name);
    [[nodiscard]] std::expected<std::filesystem::path, error> executable_directory();
    [[nodiscard]] std::expected<std::filesystem::path, error> resolve_path(const std::filesystem::path &relative);
} // namespace datacoe
