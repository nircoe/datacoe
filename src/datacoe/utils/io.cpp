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

#if DATACOE_ENABLE_ENCRYPTION
    #include <cryptopp/aes.h>
    #include <cryptopp/base64.h>
    #include <cryptopp/filters.h>
    #include <cryptopp/modes.h>
    #include <cryptopp/osrng.h>
#endif

#if DATACOE_USE_LOGCOE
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
            constexpr std::string_view ENCRYPTION_PREFIX = "DATACOE_ENCRYPTED";

#if DATACOE_ENABLE_ENCRYPTION
            // Hardcoded key, so the encryption is not secure. It's only for learning.
            constexpr CryptoPP::byte FIXED_KEY[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                                    0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F};
#endif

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

        bool is_encrypted(std::string_view contents)
        {
            return contents.starts_with(ENCRYPTION_PREFIX);
        }

#if DATACOE_ENABLE_ENCRYPTION
        std::expected<std::string, error> encrypt(const std::string &plaintext, std::string_view method)
        {
            try
            {
                throw_if_failing(fail_point::encrypt);
                CryptoPP::AutoSeededRandomPool rng;
                CryptoPP::byte iv[CryptoPP::AES::BLOCKSIZE];
                rng.GenerateBlock(iv, CryptoPP::AES::BLOCKSIZE);

                // The filters take ownership of the raw pointers, that's the CryptoPP API
                // StringSink appends, so the IV goes first and the ciphertext lands right after it
                std::string combined(reinterpret_cast<const char *>(iv), CryptoPP::AES::BLOCKSIZE);
                CryptoPP::CBC_Mode<CryptoPP::AES>::Encryption encryption(FIXED_KEY, CryptoPP::AES::DEFAULT_KEYLENGTH,
                                                                         iv);
                CryptoPP::StringSource ss1(
                    plaintext, true,
                    new CryptoPP::StreamTransformationFilter(encryption, new CryptoPP::StringSink(combined)));

                // The default Base64Encoder adds a line break every 72 chars. Keep it, old saves have them
                std::string encoded(ENCRYPTION_PREFIX);
                CryptoPP::StringSource ss2(combined, true,
                                           new CryptoPP::Base64Encoder(new CryptoPP::StringSink(encoded)));

                logcoe::debug(std::format("{}: encrypted {} bytes", method, plaintext.size()));
                return encoded;
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    make_error(error_code::encryption_failure, std::format("{}: {}", method, e.what())));
            }
        }

        std::expected<std::string, error> decrypt(const std::string &file_contents, std::string_view method)
        {
            try
            {
                throw_if_failing(fail_point::decrypt);
                if (!file_contents.starts_with(ENCRYPTION_PREFIX))
                    return std::unexpected(make_error(error_code::decryption_failure,
                                                      std::format("{}: missing encryption prefix", method)));

                const auto *encoded =
                    reinterpret_cast<const CryptoPP::byte *>(file_contents.data()) + ENCRYPTION_PREFIX.size();
                const auto encoded_size = file_contents.size() - ENCRYPTION_PREFIX.size();

                std::string decoded;
                CryptoPP::StringSource ss1(encoded, encoded_size, true,
                                           new CryptoPP::Base64Decoder(new CryptoPP::StringSink(decoded)));

                if (decoded.size() <= CryptoPP::AES::BLOCKSIZE)
                    return std::unexpected(make_error(error_code::decryption_failure,
                                                      std::format("{}: encrypted data is too short", method)));

                const auto *bytes = reinterpret_cast<const CryptoPP::byte *>(decoded.data());
                std::string plaintext;
                CryptoPP::CBC_Mode<CryptoPP::AES>::Decryption decryption(FIXED_KEY, CryptoPP::AES::DEFAULT_KEYLENGTH,
                                                                         bytes);
                CryptoPP::StringSource ss2(
                    bytes + CryptoPP::AES::BLOCKSIZE, decoded.size() - CryptoPP::AES::BLOCKSIZE, true,
                    new CryptoPP::StreamTransformationFilter(decryption, new CryptoPP::StringSink(plaintext)));

                logcoe::debug(std::format("{}: decrypted {} bytes", method, plaintext.size()));
                return plaintext;
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    make_error(error_code::decryption_failure, std::format("{}: {}", method, e.what())));
            }
        }
#else
        std::expected<std::string, error> encrypt(const std::string &, std::string_view method)
        {
            return std::unexpected(make_error(
                error_code::encryption_failure,
                std::format("{}: can't encrypt, DATACOE_ENABLE_ENCRYPTION is OFF. Set it to ON to enable encryption",
                            method)));
        }

        std::expected<std::string, error> decrypt(const std::string &, std::string_view method)
        {
            return std::unexpected(make_error(
                error_code::decryption_failure,
                std::format("{}: file is encrypted, but DATACOE_ENABLE_ENCRYPTION is OFF. Set it to ON to read it",
                            method)));
        }
#endif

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
