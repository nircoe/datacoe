#include <datacoe/utils/fail_point.hpp>
#include <datacoe/utils/io.hpp>
#include <datacoe_config.hpp>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <system_error>

#if DATACOE_LOGGING
    #include <logcoe.hpp>
#endif

// logcoe has ERROR and DEBUG enumerators that don't compile after the Windows headers,
// so datacoe_config.hpp and logcoe stay above this block
#if defined(_WIN32)
    #include <chrono>
    #include <thread>
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#endif

namespace datacoe
{
    namespace internal
    {
        namespace
        {
#if defined(_WIN32)
            constexpr int MAX_TRIES = 50;

            // Waits 2, 4, 8, 16 ms, then 20 ms for every try after that.
            void retry_pause(int attempt)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min(2 << std::min(attempt, 4), 20)));
            }

            // The two errors another process holding the file for a moment can cause.
            [[nodiscard]] bool is_transient(DWORD error)
            {
                return error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION;
            }

            [[nodiscard]] bool is_transient(const std::error_code &ec)
            {
                // Some toolchains report the Win32 error as a generic EACCES instead.
                return (ec.category() == std::system_category() && is_transient(static_cast<DWORD>(ec.value()))) ||
                       ec == std::errc::permission_denied;
            }
#endif

            [[nodiscard]] std::expected<void, error> check_readable_file(const std::filesystem::path &path,
                                                                         std::string_view method)
            {
                if (path.empty())
                    return std::unexpected(
                        make_error(error_code::invalid_argument, std::format("{}: path is empty", method)));

                std::error_code ec;
                const auto status = std::filesystem::status(path, ec);
                if (status.type() == std::filesystem::file_type::not_found)
                    return std::unexpected(make_error(error_code::file_not_found,
                                                      std::format("{}: file not found: {}", method, path_text(path))));

                if (ec)
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: could not stat {}: {}", method, path_text(path), ec.message())));

                if (!std::filesystem::is_regular_file(status))
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: not a regular file: {}", method, path_text(path))));

                return {};
            }

#if !defined(_WIN32)
            [[nodiscard]] std::expected<std::ifstream, error> open_for_read(const std::filesystem::path &path,
                                                                            std::string_view method)
            {
                const auto readable = check_readable_file(path, method);
                if (!readable) return std::unexpected(readable.error());

                std::ifstream file(path, std::ios::binary);
                if (!file.is_open())
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: could not open file: {}", method, path_text(path))));

                return file;
            }
#else
            // std::ifstream opens without FILE_SHARE_DELETE, and Windows can't rename over a file that is
            // open that way. A save would fail while a load is reading the same path.
            [[nodiscard]] std::expected<std::string, error> read_shared(const std::filesystem::path &path,
                                                                        std::string_view method)
            {
                // A save replacing the file can make it unreachable for a few ms, so the stat and the open
                // both retry on access denied.
                HANDLE file = INVALID_HANDLE_VALUE;
                for (int attempt = 0; attempt < MAX_TRIES; ++attempt)
                {
                    std::error_code ec;
                    const auto status = std::filesystem::status(path, ec);
                    if (ec == std::errc::permission_denied)
                    {
                        retry_pause(attempt);
                        continue;
                    }
                    // Anything but a plain file is reported below with its proper message.
                    if (ec || !std::filesystem::is_regular_file(status)) break;

                    file =
                        CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (file != INVALID_HANDLE_VALUE) break;
                    if (!is_transient(GetLastError())) break;
                    retry_pause(attempt);
                }
                if (file == INVALID_HANDLE_VALUE)
                {
                    const auto readable = check_readable_file(path, method);
                    if (!readable) return std::unexpected(readable.error());

                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: could not open file: {}", method, path_text(path))));
                }

                LARGE_INTEGER size{};
                std::string contents;
                bool ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0;
                if (ok)
                {
                    contents.resize(static_cast<std::size_t>(size.QuadPart));
                    std::size_t done = 0;
                    while (ok && done < contents.size())
                    {
                        DWORD got = 0;
                        const auto left = contents.size() - done;
                        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(left, 1u << 30));
                        ok = ReadFile(file, contents.data() + done, chunk, &got, nullptr) && got != 0;
                        done += got;
                    }
                }
                CloseHandle(file);

                if (!ok)
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: could not read file: {}", method, path_text(path))));

                return contents;
            }
#endif

            // Windows can refuse the rename for a moment while another save or an antivirus scan holds the
            // target, so it gets a few tries. Other errors fail at once.
            void replace_file(const std::filesystem::path &tmp, const std::filesystem::path &path, std::error_code &ec)
            {
                std::filesystem::rename(tmp, path, ec);
#if defined(_WIN32)
                // A directory in the way also reports access denied, but it never goes away.
                std::error_code ignored;
                if (ec && std::filesystem::is_directory(path, ignored)) return;

                for (int attempt = 0; ec && is_transient(ec) && attempt < MAX_TRIES; ++attempt)
                {
                    retry_pause(attempt);
                    std::filesystem::rename(tmp, path, ec);
                }
#endif
            }

            void remove_temp(const std::filesystem::path &tmp, std::string_view method)
            {
                std::error_code ec;
                if (should_fail(fail_point::remove_temp))
                    ec = std::make_error_code(std::errc::io_error);
                else
                    std::filesystem::remove(tmp, ec);
                if (ec)
                    logcoe::warning(
                        std::format("{}: could not remove temp file {}: {}", method, path_text(tmp), ec.message()));
            }

            struct temp_guard
            {
                const std::filesystem::path &tmp;
                std::string_view method;
                bool committed = false;

                ~temp_guard()
                {
                    if (committed) return;

                    // Formatting or logging the failed removal can throw, and a destructor must not.
                    try
                    {
                        remove_temp(tmp, method);
                    }
                    catch (...)
                    {
                    }
                }
            };

            std::string temp_token()
            {
                static const std::uint32_t process_random = std::random_device{}();
                static std::atomic<std::uint64_t> counter = 0;
                return std::format("{:08x}{}", process_random, counter.fetch_add(1));
            }
        } // namespace

        // u8string() can throw on MSVC for a path with broken UTF-16, and save and load log the path
        // outside of any try
        std::string path_text(const std::filesystem::path &path)
        {
            try
            {
                throw_if_failing(fail_point::path_text);
                const auto text = path.u8string();
                return std::string(text.begin(), text.end());
            }
            catch (const std::exception &)
            {
                return "<unprintable>";
            }
        }

        std::expected<std::string, error> read_file(const std::filesystem::path &path, std::string_view method)
        {
            try
            {
                throw_if_failing(fail_point::read_file);
#if defined(_WIN32)
                return read_shared(path, method);
#else
                auto file = open_for_read(path, method);
                if (!file) return std::unexpected(file.error());

                file->seekg(0, std::ios::end);
                const auto end = file->tellg();
                file->seekg(0);
                if (!*file || end < 0)
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: could not read file: {}", method, path_text(path))));

                const auto size = static_cast<std::streamsize>(end);
                std::string contents(static_cast<std::size_t>(size), '\0');
                file->read(contents.data(), size);
                if (file->gcount() != size)
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: could not read file: {}", method, path_text(path))));

                return contents;
#endif
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    make_error(error_code::file_read_failure, std::format("{}: {}", method, e.what())));
            }
        }

        // The old save is only replaced by the final rename, so a crash or a write error never destroys it.
        // A power cut can still leave a partial file after the rename, the standard library has no fsync.
        // Each save writes its own temp file next to the target, so concurrent saves and loads on one path are
        // safe and the last rename wins. A crash can leave a stray *.datacoe.tmp, nothing cleans it up. The temp
        // name adds about 20 characters to the path length.
        // The save is replaced, not written in place. A symlink pointing at the save file itself is not
        // supported (it becomes a regular file) and the permissions reset to the default. A symlinked
        // directory works.
        // Missing parent directories are created, and they stay if the write fails after that.
        std::expected<void, error> write_file(const std::filesystem::path &path,
                                              const std::string &contents,
                                              std::string_view method)
        {
            try
            {
                throw_if_failing(fail_point::write_file);
                const auto filename = path.filename();
                if (filename.empty() || filename == "." || filename == "..")
                    return std::unexpected(
                        make_error(error_code::invalid_argument,
                                   std::format("{}: path has no file name: {}", method, path_text(path))));

                std::error_code ec;
                const auto parent = path.parent_path();
                if (!parent.empty() && !std::filesystem::is_directory(parent, ec))
                {
                    std::filesystem::create_directories(parent, ec);
                    if (ec)
                        return std::unexpected(make_error(error_code::file_write_failure,
                                                          std::format("{}: could not create directory {}: {}", method,
                                                                      path_text(parent), ec.message())));
                }

                auto tmp = path;
                tmp += std::format(".{}.datacoe.tmp", temp_token());

                std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
                if (!file.is_open())
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not open file: {}", method, path_text(tmp))));

                temp_guard guard{tmp, method};

                file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
                file.close();

                if (file.fail())
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not write file: {}", method, path_text(tmp))));

                logcoe::debug(std::format("{}: wrote temp file, replacing {}", method, path_text(path)));
                replace_file(tmp, path, ec);
                if (ec)
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not replace {}: {}", method, path_text(path), ec.message())));

                guard.committed = true;
                return {};
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    make_error(error_code::file_write_failure, std::format("{}: {}", method, e.what())));
            }
        }
    } // namespace internal
} // namespace datacoe
