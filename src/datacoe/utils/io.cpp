#include <datacoe/utils/io.hpp>
#include <datacoe_config.hpp>
#include <cstdint>
#include <exception>
#include <format>
#include <fstream>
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

            void remove_temp(const std::filesystem::path &tmp, std::string_view method)
            {
                std::error_code ec;
                std::filesystem::remove(tmp, ec);
                if (ec)
                    logcoe::warning(
                        std::format("{}: could not remove temp file {}: {}", method, path_text(tmp), ec.message()));
            }
        } // namespace

        // u8string() can throw on MSVC for a path with broken UTF-16, and save and load log the path
        // outside of any try
        std::string path_text(const std::filesystem::path &path)
        {
            try
            {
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
                auto file = open_for_read(path, method);
                if (!file) return std::unexpected(file.error());

                std::error_code ec;
                const auto size = std::filesystem::file_size(path, ec);
                if (ec)
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: could not read file: {}", method, path_text(path))));

                std::string contents(size, '\0');
                file->read(contents.data(), static_cast<std::streamsize>(size));
                if (static_cast<std::uintmax_t>(file->gcount()) != size)
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("{}: could not read file: {}", method, path_text(path))));

                return contents;
            }
            catch (const std::exception &e)
            {
                return std::unexpected(
                    make_error(error_code::file_read_failure, std::format("{}: {}", method, e.what())));
            }
        }

        // The old save is only replaced by the final rename, so a crash or a write error never destroys it.
        // A power cut can still leave a partial file after the rename, the standard library has no fsync.
        // <path>.datacoe.tmp is reserved. Concurrent saves to the same path share it and are not supported.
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
                tmp += ".datacoe.tmp";

                std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
                if (!file.is_open())
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not open file: {}", method, path_text(tmp))));

                file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
                file.close();

                if (file.fail())
                {
                    remove_temp(tmp, method);
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not write file: {}", method, path_text(tmp))));
                }

                logcoe::debug(std::format("{}: wrote temp file, replacing {}", method, path_text(path)));
                std::filesystem::rename(tmp, path, ec);
                if (ec)
                {
                    remove_temp(tmp, method);
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("{}: could not replace {}: {}", method, path_text(path), ec.message())));
                }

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
