#include <datacoe/utils/crypto.hpp>
#include <datacoe/utils/fail_point.hpp>
#include <datacoe/utils/io.hpp>
#include <datacoe/utils/logger.hpp>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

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
#else
    #include <fcntl.h>
    #include <unistd.h>
    #include <cerrno>
    #include <fstream>
#endif

#if defined(__EMSCRIPTEN__)
extern "C"
{
    int datacoe_web_available(const char *path);
    int datacoe_web_sync(const char *path);
}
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
#endif

            constexpr std::size_t MAX_CHUNK = 1u << 30;

            class new_file
            {
#if defined(_WIN32)
                HANDLE m_file = INVALID_HANDLE_VALUE;
#else
                int m_file = -1;
#endif

                bool close()
                {
#if defined(_WIN32)
                    return m_file == INVALID_HANDLE_VALUE ||
                           CloseHandle(std::exchange(m_file, INVALID_HANDLE_VALUE)) != 0;
#else
                    return m_file == -1 || ::close(std::exchange(m_file, -1)) == 0;
#endif
                }

            public:
                new_file() = default;

                new_file(const new_file &) = delete;
                new_file &operator=(const new_file &) = delete;

                ~new_file() { close(); }

                [[nodiscard]] bool open(const std::filesystem::path &path)
                {
#if defined(_WIN32)
                    m_file =
                        CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                    return m_file != INVALID_HANDLE_VALUE;
#else
                    m_file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
                    return m_file != -1;
#endif
                }

                [[nodiscard]] bool write(std::string_view contents)
                {
                    bool ok = true;
                    while (ok && !contents.empty())
                    {
                        const auto chunk = std::min(contents.size(), MAX_CHUNK);
#if defined(_WIN32)
                        DWORD count = 0;
                        ok = WriteFile(m_file, contents.data(), static_cast<DWORD>(chunk), &count, nullptr) &&
                             count != 0;
                        contents.remove_prefix(count);
#else
                        const auto count = ::write(m_file, contents.data(), chunk);
                        if (count > 0)
                            contents.remove_prefix(static_cast<std::size_t>(count));
                        else
                            ok = count == -1 && errno == EINTR;
#endif
                    }
                    return close() && ok;
                }
            };

            [[nodiscard]] std::error_code flush_to_disk([[maybe_unused]] const std::filesystem::path &path,
                                                        [[maybe_unused]] std::string_view method)
            {
#if defined(_WIN32)
                HANDLE file = INVALID_HANDLE_VALUE;
                for (int attempt = 0;; ++attempt)
                {
                    file =
                        CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (file != INVALID_HANDLE_VALUE) break;
                    const DWORD open_code = GetLastError();
                    if (!is_transient(open_code) || attempt >= MAX_TRIES)
                        return {static_cast<int>(open_code), std::system_category()};
                    retry_pause(attempt);
                }

                const DWORD code = FlushFileBuffers(file) ? ERROR_SUCCESS : GetLastError();
                CloseHandle(file);
                return {static_cast<int>(code), std::system_category()};
#elif defined(__EMSCRIPTEN__)
                // Files are only in memory here, and with -sASYNCIFY fsync can pause in the middle of a save
                return {};
#else
                const int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
                if (file == -1) return {errno, std::generic_category()};

    #if defined(__APPLE__)
                // fsync on macOS stops at the drive's own cache. Some file systems don't support F_FULLFSYNC.
                const int full_flush_code = fcntl(file, F_FULLFSYNC) != -1 ? 0 : errno;
                const bool flushed = full_flush_code == 0 || fsync(file) == 0;
    #else
                const bool flushed = fsync(file) == 0;
    #endif
                const int code = flushed ? 0 : errno;
                close(file);
    #if defined(__APPLE__)
                if (full_flush_code != 0)
                    get_logger().warning(std::format("{}: F_FULLFSYNC failed on {}, used fsync: {}", method,
                                                     path_text(path),
                                                     std::generic_category().message(full_flush_code)));
    #endif
                return {code, std::generic_category()};
#endif
            }

#if defined(__EMSCRIPTEN__)
            [[nodiscard]] bool is_stored_path(const std::filesystem::path &path)
            {
                return std::filesystem::absolute(path).lexically_normal().native().starts_with("/datacoe/");
            }

            [[nodiscard]] std::expected<void, error> check_stored_path(const std::filesystem::path &path,
                                                                       std::string_view method)
            {
                if (!is_stored_path(path))
                    return std::unexpected(make_error(
                        error_code::invalid_argument,
                        std::format("{}: on the web, saves must be under /datacoe/, use user_data_directory(): {}",
                                    method, path_text(path))));

                return {};
            }
#endif

            [[nodiscard]] std::expected<void, error> check_regular_file(const std::filesystem::path &path,
                                                                        const std::filesystem::file_status &status,
                                                                        const std::error_code &ec,
                                                                        error_code failure,
                                                                        std::string_view method)
            {
                if (status.type() == std::filesystem::file_type::not_found)
                    return std::unexpected(make_error(error_code::file_not_found,
                                                      std::format("{}: file not found: {}", method, path_text(path))));

                if (ec)
                    return std::unexpected(make_error(
                        failure, std::format("{}: could not stat {}: {}", method, path_text(path), ec.message())));

                if (!std::filesystem::is_regular_file(status))
                    return std::unexpected(
                        make_error(failure, std::format("{}: not a regular file: {}", method, path_text(path))));

                return {};
            }

            [[nodiscard]] std::expected<void, error> check_readable_file(const std::filesystem::path &path,
                                                                         std::string_view method)
            {
                if (path.empty())
                    return std::unexpected(
                        make_error(error_code::invalid_argument, std::format("{}: path is empty", method)));

                std::error_code ec;
                const auto status = std::filesystem::status(path, ec);
#if defined(__EMSCRIPTEN__)
                if (status.type() == std::filesystem::file_type::not_found && is_stored_path(path) &&
                    !datacoe_web_available(path.c_str()))
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: browser storage is blocked for {}", method, path_text(path))));
#endif
                return check_regular_file(path, status, ec, error_code::file_read_failure, method);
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

            [[nodiscard]] std::expected<std::string, error> read_stream(const std::filesystem::path &path,
                                                                        std::string_view method)
            {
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
                        const auto chunk = static_cast<DWORD>(std::min(left, MAX_CHUNK));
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
#if defined(_WIN32)
                const auto move_file = [&]
                {
                    const bool moved =
                        MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
                    ec.assign(moved ? 0 : static_cast<int>(GetLastError()), std::system_category());
                };
                move_file();

                // A directory in the way also reports access denied, but it never goes away.
                std::error_code ignored;
                if (ec && std::filesystem::is_directory(path, ignored)) return;

                for (int attempt = 0; ec && is_transient(static_cast<DWORD>(ec.value())) && attempt < MAX_TRIES;
                     ++attempt)
                {
                    retry_pause(attempt);
                    move_file();
                }
#else
                std::filesystem::rename(tmp, path, ec);
#endif
            }

#if !defined(_WIN32)
            void flush_folder(const std::filesystem::path &parent, std::string_view method)
            {
                try
                {
                    const auto folder = parent.empty() ? std::filesystem::path(".") : parent;
                    const auto ec = should_fail(fail_point::flush_folder) ? std::make_error_code(std::errc::io_error)
                                                                          : flush_to_disk(folder, method);
                    if (ec)
                        get_logger().warning(
                            std::format("{}: could not flush folder {}: {}", method, path_text(folder), ec.message()));
                }
                // The change is already in place, so a throw here must not report it as failed
                catch (...)
                {
                }
            }
#endif

            // Returns false with no error when there was nothing to delete
            [[nodiscard]] bool remove_file(const std::filesystem::path &path, std::error_code &ec)
            {
#if defined(_WIN32)
                // std::filesystem::remove can report errno values here (MinGW), which is_transient doesn't know
                DWORD code = ERROR_SUCCESS;
                for (int attempt = 0;; ++attempt)
                {
                    code = DeleteFileW(path.c_str()) ? ERROR_SUCCESS : GetLastError();
                    if (!is_transient(code) || attempt >= MAX_TRIES) break;
                    retry_pause(attempt);
                }

                if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
                {
                    ec.clear();
                    return false;
                }
                ec.assign(static_cast<int>(code), std::system_category());
                return !ec;
#else
                return std::filesystem::remove(path, ec);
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
                    get_logger().warning(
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

        // u8string() can throw on MSVC for a path with broken UTF-16, and logging a path must not fail a save or load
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

        bool has_file_name(const std::filesystem::path &path)
        {
            const auto filename = path.filename();

            return !filename.empty() && filename != "." && filename != "..";
        }

        std::expected<std::string, error> read_file(const std::filesystem::path &path, std::string_view method)
        {
            try
            {
                get_logger().debug(std::format("{}: loading from {}", method, path_text(path)));
                throw_if_failing(fail_point::read_file);
#if defined(_WIN32)
                auto contents = read_shared(path, method);
#else
                auto contents = read_stream(path, method);
#endif
                if (contents)
                    get_logger().info(std::format("{}: loaded {} ({} bytes, encrypted {})", method, path_text(path),
                                                  contents->size(), is_encrypted(*contents) ? "yes" : "no"));
                return contents;
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    make_error(error_code::file_read_failure, std::format("{}: {}", method, e.what())));
            }
        }

        // The old save is only replaced by the final rename, so a crash or a write error never destroys it.
        // A power cut leaves the old save or the new one, never a partial file. Folders made by the save are not
        // flushed, so a power cut can lose the first save in a new folder.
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
                get_logger().debug(std::format("{}: saving to {}", method, path_text(path)));
                throw_if_failing(fail_point::write_file);
                if (!has_file_name(path))
                    return std::unexpected(
                        make_error(error_code::invalid_argument,
                                   std::format("{}: path has no file name: {}", method, path_text(path))));

#if defined(__EMSCRIPTEN__)
                const auto stored = check_stored_path(path, method);
                if (!stored) return stored;

#endif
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

                new_file file;
                if (!file.open(tmp))
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not open file: {}", method, path_text(tmp))));

                temp_guard guard{tmp, method};

                if (!file.write(contents))
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not write file: {}", method, path_text(tmp))));

                ec = should_fail(fail_point::flush_file) ? std::make_error_code(std::errc::io_error)
                                                         : flush_to_disk(tmp, method);
                if (ec)
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not flush {}: {}", method, path_text(tmp), ec.message())));

                get_logger().debug(std::format("{}: wrote temp file, replacing {}", method, path_text(path)));
                replace_file(tmp, path, ec);
                if (ec)
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not replace {}: {}", method, path_text(path), ec.message())));

                guard.committed = true;
#if !defined(_WIN32)
                flush_folder(parent, method);
#endif
#if defined(__EMSCRIPTEN__)
                if (!datacoe_web_sync(path.c_str()))
                    return std::unexpected(make_error(
                        error_code::file_write_failure,
                        std::format("{}: browser storage is blocked, {} is only in memory", method, path_text(path))));
#endif
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    make_error(error_code::file_write_failure, std::format("{}: {}", method, e.what())));
            }

            get_logger().info(std::format("{}: saved {} ({} bytes, encrypted {})", method, path_text(path),
                                          contents.size(), is_encrypted(contents) ? "yes" : "no"));
            return {};
        }

        std::expected<void, error> delete_file(const std::filesystem::path &path, std::string_view method)
        {
            try
            {
                throw_if_failing(fail_point::delete_file);
                if (!has_file_name(path))
                    return std::unexpected(
                        make_error(error_code::invalid_argument,
                                   std::format("{}: path has no file name: {}", method, path_text(path))));

#if defined(__EMSCRIPTEN__)
                const auto stored = check_stored_path(path, method);
                if (!stored) return stored;

                if (!datacoe_web_available(path.c_str()))
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: browser storage is blocked for {}", method, path_text(path))));

#endif
                std::error_code ec;
                auto status = std::filesystem::status(path, ec);
#if defined(_WIN32)
                // A save replacing the file can make it unreachable for a few ms
                for (int attempt = 0; ec == std::errc::permission_denied && attempt < MAX_TRIES; ++attempt)
                {
                    retry_pause(attempt);
                    status = std::filesystem::status(path, ec);
                }
#endif
                const auto deletable = check_regular_file(path, status, ec, error_code::file_write_failure, method);
                if (!deletable) return deletable;

                const bool removed = remove_file(path, ec);
                if (ec)
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not delete {}: {}", method, path_text(path), ec.message())));
                if (!removed)
                    return std::unexpected(make_error(error_code::file_not_found,
                                                      std::format("{}: file not found: {}", method, path_text(path))));

#if !defined(_WIN32)
                flush_folder(path.parent_path(), method);
#endif
#if defined(__EMSCRIPTEN__)
                if (!datacoe_web_sync(path.c_str()))
                    return std::unexpected(make_error(
                        error_code::file_write_failure,
                        std::format("{}: browser storage is blocked, {} is still stored", method, path_text(path))));
#endif
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    make_error(error_code::file_write_failure, std::format("{}: {}", method, e.what())));
            }

            get_logger().info(std::format("{}: deleted {}", method, path_text(path)));
            return {};
        }

        bool is_too_deep(std::string_view text)
        {
            std::int64_t depth = 0;
            bool in_string = false;

            for (std::size_t i = 0; i < text.size(); ++i)
            {
                const char c = text[i];
                if (c == '"')
                    in_string = !in_string;
                else if (in_string)
                {
                    if (c == '\\') ++i;
                }
                else if (c == '[' || c == '{')
                {
                    if (++depth > MAX_DEPTH) return true;
                }
                else if (c == ']' || c == '}')
                    --depth;
            }
            return false;
        }
    } // namespace internal
} // namespace datacoe
