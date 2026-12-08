#pragma once

#include <datacoe/saveable.hpp>
#include <datacoe/utils/error.hpp>
#include <datacoe/utils/io.hpp>
#include <datacoe_config.hpp>
#include <nlohmann/json.hpp>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#if DATACOE_USE_LOGCOE
    #include <logcoe.hpp>
#endif

namespace datacoe
{
    // The body sits in an if constexpr so a type that isn't saveable only shows the static_assert message,
    // without the template error wall from nlohmann. The else branch is never reached.
    template <typename T>
    [[nodiscard]] std::expected<void, error> save(const std::filesystem::path &path,
                                                  const T &data,
                                                  bool encrypt = false)
    {
        static_assert(saveable<T>,
                      "datacoe::save<T>: T is not saveable. It needs a default constructor, copy support and "
                      "to_json/from_json, add NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(T, members...) "
                      "right after the struct");

        if constexpr (saveable<T>)
        {
            constexpr std::string_view NAME = "datacoe::save()";
            logcoe::debug(std::format("{}: saving to {}", NAME, internal::path_text(path)));

            std::string text;
            try
            {
                const nlohmann::json j = data;
                text = j.dump();

                // NaN and Inf are dumped as null and binary values as an object. Such a save would write fine
                // but never load, and it would replace the last good one. The in-memory value still converts
                // back, so the check has to go through the dumped text.
                [[maybe_unused]] const auto loaded_back = nlohmann::json::parse(text).get<T>();
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    internal::make_error(error_code::serialization_failure, std::format("{}: {}", NAME, e.what())));
            }

            if (encrypt)
            {
                auto encrypted = internal::encrypt(text, NAME);
                if (!encrypted) return std::unexpected(encrypted.error());
                text = std::move(*encrypted);
            }

            auto written = internal::write_file(path, text, NAME);
            if (!written) return std::unexpected(written.error());

            logcoe::info(std::format("{}: saved {} ({} bytes, encrypted {})", NAME, internal::path_text(path),
                                     text.size(), encrypt ? "yes" : "no"));
            return {};
        }
        else
        {
            return std::unexpected(error{});
        }
    }

    // The body sits in an if constexpr for the same reason as in save.
    template <typename T>
    [[nodiscard]] std::expected<T, error> load(const std::filesystem::path &path)
    {
        static_assert(saveable<T>,
                      "datacoe::load<T>: T is not saveable. It needs a default constructor, copy support and "
                      "to_json/from_json, add NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(T, members...) "
                      "right after the struct");

        if constexpr (saveable<T>)
        {
            constexpr std::string_view NAME = "datacoe::load()";
            logcoe::debug(std::format("{}: loading from {}", NAME, internal::path_text(path)));

            auto contents = internal::read_file(path, NAME);
            if (!contents) return std::unexpected(contents.error());

            const auto bytes = contents->size();
            const bool encrypted = internal::is_encrypted(*contents);
            if (encrypted)
            {
                auto plain = internal::decrypt(*contents, NAME);
                if (!plain) return std::unexpected(plain.error());
                contents = std::move(plain);
            }

            nlohmann::json j;
            try
            {
                j = nlohmann::json::parse(*contents);
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    internal::make_error(error_code::parse_failure, std::format("{}: {}", NAME, e.what())));
            }

            std::optional<T> value;
            try
            {
                value.emplace(j.get<T>());
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    internal::make_error(error_code::deserialization_failure, std::format("{}: {}", NAME, e.what())));
            }

            logcoe::info(std::format("{}: loaded {} ({} bytes, encrypted {})", NAME, internal::path_text(path), bytes,
                                     encrypted ? "yes" : "no"));
            return std::move(*value);
        }
        else
        {
            return std::unexpected(error{});
        }
    }
} // namespace datacoe
