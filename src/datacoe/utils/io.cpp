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

            [[nodiscard]] std::expected<void, error> check_readable_file(const std::filesystem::path &path)
            {
                if (path.empty()) return std::unexpected(make_error(error_code::invalid_argument, "path is empty"));

                std::error_code ec;
                const auto status = std::filesystem::status(path, ec);
                if (status.type() == std::filesystem::file_type::not_found)
                    return std::unexpected(
                        make_error(error_code::file_not_found, std::format("file not found: {}", path_text(path))));

                if (ec)
                    return std::unexpected(
                        make_error(error_code::file_read_failure,
                                   std::format("could not stat {}: {}", path_text(path), ec.message())));

                if (!std::filesystem::is_regular_file(status))
                    return std::unexpected(make_error(error_code::file_read_failure,
                                                      std::format("not a regular file: {}", path_text(path))));

                return {};
            }

            [[nodiscard]] std::expected<std::ifstream, error> open_for_read(const std::filesystem::path &path)
            {
                const auto readable = check_readable_file(path);
                if (!readable) return std::unexpected(readable.error());

                std::ifstream file(path, std::ios::binary);
                if (!file.is_open())
                    return std::unexpected(make_error(error_code::file_read_failure,
                                                      std::format("could not open file: {}", path_text(path))));

                return file;
            }
        } // namespace

        // path.string() can throw on MSVC, u8string() can't
        std::string path_text(const std::filesystem::path &path)
        {
            const auto text = path.u8string();
            return std::string(text.begin(), text.end());
        }

        void log_debug(std::string_view message)
        {
            logcoe::debug(std::string(message));
        }

        void log_info(std::string_view message)
        {
            logcoe::info(std::string(message));
        }

        bool is_encrypted(std::string_view contents)
        {
            return contents.starts_with(ENCRYPTION_PREFIX);
        }

#if DATACOE_ENABLE_ENCRYPTION
        std::expected<std::string, error> encrypt(const std::string &plaintext)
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

                logcoe::debug(std::format("encrypted {} bytes", plaintext.size()));
                return encoded;
            }
            catch (const std::exception &e)
            {
                return std::unexpected(make_error(error_code::encryption_failure, e.what()));
            }
        }

        std::expected<std::string, error> decrypt(const std::string &file_contents)
        {
            try
            {
                if (!file_contents.starts_with(ENCRYPTION_PREFIX))
                    return std::unexpected(make_error(error_code::decryption_failure, "missing encryption prefix"));

                const auto *encoded =
                    reinterpret_cast<const CryptoPP::byte *>(file_contents.data()) + ENCRYPTION_PREFIX.size();
                const auto encoded_size = file_contents.size() - ENCRYPTION_PREFIX.size();

                std::string decoded;
                CryptoPP::StringSource ss1(encoded, encoded_size, true,
                                           new CryptoPP::Base64Decoder(new CryptoPP::StringSink(decoded)));

                if (decoded.size() <= CryptoPP::AES::BLOCKSIZE)
                    return std::unexpected(make_error(error_code::decryption_failure, "encrypted data is too short"));

                const auto *bytes = reinterpret_cast<const CryptoPP::byte *>(decoded.data());
                std::string plaintext;
                CryptoPP::CBC_Mode<CryptoPP::AES>::Decryption decryption(FIXED_KEY, CryptoPP::AES::DEFAULT_KEYLENGTH,
                                                                         bytes);
                CryptoPP::StringSource ss2(
                    bytes + CryptoPP::AES::BLOCKSIZE, decoded.size() - CryptoPP::AES::BLOCKSIZE, true,
                    new CryptoPP::StreamTransformationFilter(decryption, new CryptoPP::StringSink(plaintext)));

                logcoe::debug(std::format("decrypted {} bytes", plaintext.size()));
                return plaintext;
            }
            catch (const std::exception &e)
            {
                return std::unexpected(make_error(error_code::decryption_failure, e.what()));
            }
        }
#else
        std::expected<std::string, error> encrypt(const std::string &)
        {
            return std::unexpected(
                make_error(error_code::encryption_failure,
                           "can't encrypt, DATACOE_ENABLE_ENCRYPTION is OFF. Set it to ON to enable encryption"));
        }

        std::expected<std::string, error> decrypt(const std::string &)
        {
            return std::unexpected(
                make_error(error_code::decryption_failure,
                           "file is encrypted, but DATACOE_ENABLE_ENCRYPTION is OFF. Set it to ON to read it"));
        }
#endif

        std::expected<std::string, error> read_file(const std::filesystem::path &path)
        {
            try
            {
                auto file = open_for_read(path);
                if (!file) return std::unexpected(file.error());

                std::error_code ec;
                const auto size = std::filesystem::file_size(path, ec);
                if (ec)
                    return std::unexpected(make_error(error_code::file_read_failure,
                                                      std::format("could not read file: {}", path_text(path))));

                std::string contents(size, '\0');
                file->read(contents.data(), static_cast<std::streamsize>(size));
                if (static_cast<std::uintmax_t>(file->gcount()) != size)
                    return std::unexpected(make_error(error_code::file_read_failure,
                                                      std::format("could not read file: {}", path_text(path))));

                return contents;
            }
            catch (const std::exception &e)
            {
                return std::unexpected(make_error(error_code::file_read_failure, e.what()));
            }
        }

        // The old save is only replaced by the final rename, so a crash or a write error never destroys it.
        // A power cut can still leave a partial file after the rename, the standard library has no fsync.
        // <path>.datacoe.tmp is reserved. Concurrent saves to the same path share it and are not supported.
        // The save is replaced, not written in place. A symlink pointing at the save file itself is not
        // supported (it becomes a regular file) and the permissions reset to the default. A symlinked
        // directory works.
        std::expected<void, error> write_file(const std::filesystem::path &path, const std::string &contents)
        {
            try
            {
                const auto filename = path.filename();
                if (filename.empty() || filename == "." || filename == "..")
                    return std::unexpected(make_error(error_code::invalid_argument,
                                                      std::format("path has no file name: {}", path_text(path))));

                auto tmp = path;
                tmp += ".datacoe.tmp";

                std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
                if (!file.is_open())
                    return std::unexpected(make_error(error_code::file_write_failure,
                                                      std::format("could not open file: {}", path_text(tmp))));

                file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
                file.close();

                std::error_code ec;
                if (file.fail())
                {
                    std::filesystem::remove(tmp, ec);
                    if (ec)
                        logcoe::warning(std::format("could not remove temp file {}: {}", path_text(tmp), ec.message()));
                    return std::unexpected(make_error(error_code::file_write_failure,
                                                      std::format("could not write file: {}", path_text(tmp))));
                }

                logcoe::debug(std::format("wrote temp file, replacing {}", path_text(path)));
                std::filesystem::rename(tmp, path, ec);
                if (ec)
                {
                    std::error_code remove_ec;
                    std::filesystem::remove(tmp, remove_ec);
                    if (remove_ec)
                        logcoe::warning(
                            std::format("could not remove temp file {}: {}", path_text(tmp), remove_ec.message()));
                    return std::unexpected(
                        make_error(error_code::file_write_failure,
                                   std::format("could not replace {}: {}", path_text(path), ec.message())));
                }

                return {};
            }
            catch (const std::exception &e)
            {
                return std::unexpected(make_error(error_code::file_write_failure, e.what()));
            }
        }
    } // namespace internal
} // namespace datacoe
