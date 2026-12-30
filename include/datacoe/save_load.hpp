#pragma once

#include <datacoe/encryption_key.hpp>
#include <datacoe/saveable.hpp>
#include <datacoe/utils/crypto.hpp>
#include <datacoe/utils/error.hpp>
#include <datacoe/utils/io.hpp>
#include <datacoe/utils/work_queue.hpp>
#include <datacoe_config.hpp>
#include <nlohmann/json.hpp>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#if DATACOE_LOGGING
    #include <logcoe.hpp>
#endif

namespace datacoe
{
    namespace internal
    {
        template <typename T>
        void require_saveable()
        {
            static_assert(saveable<T>, "T is not saveable. It needs a default constructor, copy support and "
                                       "to_json/from_json, add DATACOE_SAVEABLE(T, members...) right after the struct");
        }

        // A null key means a plain save.
        // The body sits in an if constexpr so a type that isn't saveable only shows the static_assert message,
        // without the template error wall from nlohmann. The else branch is never reached.
        template <typename T>
        [[nodiscard]] std::expected<void, error> save_file(const std::filesystem::path &path,
                                                           const T &data,
                                                           const encryption_key *key,
                                                           std::string_view method)
        {
            require_saveable<T>();

            if constexpr (saveable<T>)
            {
                logcoe::debug(std::format("{}: saving to {}", method, path_text(path)));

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
                        make_error(error_code::serialization_failure, std::format("{}: {}", method, e.what())));
                }

                if (key)
                {
                    auto encrypted = encrypt(text, *key, method);
                    if (!encrypted) return std::unexpected(encrypted.error());
                    text = std::move(*encrypted);
                }

                auto written = write_file(path, text, method);
                if (!written) return std::unexpected(written.error());

                logcoe::info(std::format("{}: saved {} ({} bytes, encrypted {})", method, path_text(path), text.size(),
                                         key ? "yes" : "no"));
                return {};
            }
            else
            {
                return std::unexpected(error{});
            }
        }

        // The body sits in an if constexpr for the same reason as in save_file.
        template <typename T>
        [[nodiscard]] std::expected<T, error> load_file(const std::filesystem::path &path,
                                                        const encryption_key *key,
                                                        std::string_view method)
        {
            require_saveable<T>();

            if constexpr (saveable<T>)
            {
                logcoe::debug(std::format("{}: loading from {}", method, path_text(path)));

                auto contents = read_file(path, method);
                if (!contents) return std::unexpected(contents.error());

                const auto bytes = contents->size();
                if (key)
                {
                    auto plain = decrypt(*contents, *key, method);
                    if (!plain) return std::unexpected(plain.error());
                    contents = std::move(plain);
                }
                else if (is_encrypted(*contents))
                {
                    return std::unexpected(make_error(
                        error_code::encryption_mismatch,
                        std::format(
                            "{}: the file is encrypted, pass the key to load it. Encrypted saves from older datacoe "
                            "versions can't be read",
                            method)));
                }

                nlohmann::json j;
                try
                {
                    j = nlohmann::json::parse(*contents);
                }
                catch (const std::exception &e)
                {
                    return std::unexpected(
                        make_error(error_code::parse_failure, std::format("{}: {}", method, e.what())));
                }

                std::optional<T> value;
                try
                {
                    value.emplace(j.get<T>());
                }
                catch (const std::exception &e)
                {
                    return std::unexpected(
                        make_error(error_code::deserialization_failure, std::format("{}: {}", method, e.what())));
                }

                logcoe::info(std::format("{}: loaded {} ({} bytes, encrypted {})", method, path_text(path), bytes,
                                         key ? "yes" : "no"));
                return std::move(*value);
            }
            else
            {
                return std::unexpected(error{});
            }
        }

        // Made absolute at the call, so changing the working folder later doesn't move the save. A path without a file
        // name stays as is, because absolute() can turn it into one that gives a different error.
        [[nodiscard]] inline std::filesystem::path absolute_path(std::filesystem::path path)
        {
            if (!has_file_name(path)) return path;

            std::error_code ec;
            auto absolute = std::filesystem::absolute(path, ec);
            return ec ? path : absolute;
        }

        template <typename Result, typename Work>
        [[nodiscard]] std::future<Result> queue_task(Work work)
        {
            // Only the queued function owns the work and what it captured, so both are freed once it has run, even
            // while the caller keeps the future. Shared, because std::function needs a lambda that can be copied.
            auto queued =
                std::make_shared<std::pair<Work, std::promise<Result>>>(std::move(work), std::promise<Result>{});
            auto result = queued->second.get_future();
            queue_work(
                [queued]()
                {
                    try
                    {
                        queued->second.set_value(queued->first());
                    }
                    catch (...)
                    {
                        queued->second.set_exception(std::current_exception());
                    }
                });
            return result;
        }

        template <typename T>
        [[nodiscard]] std::future<std::expected<void, error>> queue_save(std::filesystem::path path,
                                                                         T &&data,
                                                                         std::optional<encryption_key> key)
        {
            static constexpr std::string_view METHOD = "datacoe::save_async()";

            if constexpr (saveable<T>)
            {
                return queue_task<std::expected<void, error>>(
                    [path = absolute_path(std::move(path)), data = std::move(data), key]()
                    { return save_file(path, data, key ? &*key : nullptr, METHOD); });
            }
            else
            {
                require_saveable<T>();
                return {};
            }
        }

        template <typename T>
        [[nodiscard]] std::future<std::expected<T, error>> queue_load(std::filesystem::path path,
                                                                      std::optional<encryption_key> key)
        {
            static constexpr std::string_view METHOD = "datacoe::load_async()";

            if constexpr (saveable<T>)
            {
                return queue_task<std::expected<T, error>>(
                    [path = absolute_path(std::move(path)), key]()
                    { return load_file<T>(path, key ? &*key : nullptr, METHOD); });
            }
            else
            {
                require_saveable<T>();
                return {};
            }
        }
    } // namespace internal

    template <typename T>
    [[nodiscard]] std::expected<void, error> save(const std::filesystem::path &path, const T &data)
    {
        wait_for_pending();
        return internal::save_file(path, data, nullptr, "datacoe::save()");
    }

    template <typename T>
    [[nodiscard]] std::expected<void, error> save(const std::filesystem::path &path,
                                                  const T &data,
                                                  const encryption_key &key)
    {
        wait_for_pending();
        return internal::save_file(path, data, &key, "datacoe::save()");
    }

    template <typename T>
    [[nodiscard]] std::future<std::expected<void, error>> save_async(std::filesystem::path path, T data)
    {
        return internal::queue_save<T>(std::move(path), std::move(data), std::nullopt);
    }

    template <typename T>
    [[nodiscard]] std::future<std::expected<void, error>> save_async(std::filesystem::path path,
                                                                     T data,
                                                                     const encryption_key &key)
    {
        return internal::queue_save<T>(std::move(path), std::move(data), key);
    }

    template <typename T>
    [[nodiscard]] std::expected<T, error> load(const std::filesystem::path &path)
    {
        wait_for_pending();
        return internal::load_file<T>(path, nullptr, "datacoe::load()");
    }

    template <typename T>
    [[nodiscard]] std::expected<T, error> load(const std::filesystem::path &path, const encryption_key &key)
    {
        wait_for_pending();
        return internal::load_file<T>(path, &key, "datacoe::load()");
    }

    [[nodiscard]] inline std::expected<void, error> delete_save(const std::filesystem::path &path)
    {
        // A save still in the queue would bring the file back
        wait_for_pending();
        auto deleted = internal::delete_file(path, "datacoe::delete_save()");
        if (deleted) logcoe::info(std::format("datacoe::delete_save(): deleted {}", internal::path_text(path)));
        return deleted;
    }

    template <typename T>
    [[nodiscard]] std::future<std::expected<T, error>> load_async(std::filesystem::path path)
    {
        return internal::queue_load<T>(std::move(path), std::nullopt);
    }

    template <typename T>
    [[nodiscard]] std::future<std::expected<T, error>> load_async(std::filesystem::path path, const encryption_key &key)
    {
        return internal::queue_load<T>(std::move(path), key);
    }
} // namespace datacoe
