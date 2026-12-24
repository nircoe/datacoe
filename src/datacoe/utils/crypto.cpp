#include <datacoe/utils/crypto.hpp>
#include <datacoe/utils/random.hpp>
#include <datacoe_config.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>

#if DATACOE_ENCRYPTION
    #include <monocypher/monocypher.h>
#endif

#if DATACOE_LOGGING
    #include <logcoe.hpp>
#endif

namespace datacoe
{
    namespace internal
    {
        namespace
        {
            constexpr std::string_view MAGIC = "DATACOE";

            [[nodiscard]] error plain_file_error(std::string_view method)
            {
                return make_error(
                    error_code::encryption_mismatch,
                    std::format("{}: a key was given, but the file is not an encrypted save. It's plain, or damaged",
                                method));
            }
        } // namespace

        bool is_encrypted(std::string_view contents)
        {
            return contents.starts_with(MAGIC);
        }

#if DATACOE_ENCRYPTION
        namespace
        {
            // File layout: magic, version, nonce, tag, ciphertext
            constexpr char FORMAT_VERSION = 1;
            constexpr std::size_t NONCE_OFFSET = MAGIC.size() + sizeof(FORMAT_VERSION);
            constexpr std::size_t NONCE_SIZE = 24;
            constexpr std::size_t TAG_OFFSET = NONCE_OFFSET + NONCE_SIZE;
            constexpr std::size_t TAG_SIZE = 16;
            constexpr std::size_t HEADER_SIZE = TAG_OFFSET + TAG_SIZE;
            static_assert(HEADER_SIZE == 48);

            [[nodiscard]] std::expected<void, error> check_key(const encryption_key &key, std::string_view method)
            {
                if (key == encryption_key{})
                    return std::unexpected(
                        make_error(error_code::invalid_argument, std::format("{}: the key is all zeros", method)));
                return {};
            }

            [[nodiscard]] error decryption_error(std::string_view method, std::string_view reason)
            {
                return make_error(error_code::decryption_failure, std::format("{}: {}", method, reason));
            }
        } // namespace

        std::expected<std::string, error> encrypt(const std::string &plaintext,
                                                  const encryption_key &key,
                                                  std::string_view method)
        {
            if (const auto valid = check_key(key, method); !valid) return std::unexpected(valid.error());

            std::string contents(HEADER_SIZE + plaintext.size(), '\0');
            std::ranges::copy(MAGIC, contents.begin());
            contents[MAGIC.size()] = FORMAT_VERSION;

            // Two saves with the same key and nonce would leak their text. 24 random bytes are enough to never
            // repeat in practice. A weaker random source could repeat, so a failed call fails the save.
            auto *bytes = reinterpret_cast<std::uint8_t *>(contents.data());
            if (!random_bytes({bytes + NONCE_OFFSET, NONCE_SIZE}))
                return std::unexpected(
                    make_error(error_code::encryption_failure, std::format("{}: the OS gave no random bytes", method)));

            // The magic and version go in as additional data, so changing them breaks the tag too
            crypto_aead_lock(bytes + HEADER_SIZE, bytes + TAG_OFFSET, key.data(), bytes + NONCE_OFFSET, bytes,
                             NONCE_OFFSET, reinterpret_cast<const std::uint8_t *>(plaintext.data()), plaintext.size());

            logcoe::debug(std::format("{}: encrypted {} bytes", method, plaintext.size()));
            return contents;
        }

        std::expected<std::string, error> decrypt(const std::string &file_contents,
                                                  const encryption_key &key,
                                                  std::string_view method)
        {
            if (const auto valid = check_key(key, method); !valid) return std::unexpected(valid.error());

            // Loading it anyway would let anyone swap an encrypted save for a plain JSON file
            if (!is_encrypted(file_contents)) return std::unexpected(plain_file_error(method));
            if (file_contents.size() < HEADER_SIZE)
                return std::unexpected(decryption_error(method, "the encrypted save is too short"));
            if (file_contents[MAGIC.size()] != FORMAT_VERSION)
                return std::unexpected(decryption_error(method, "unsupported encrypted save version"));

            const auto *bytes = reinterpret_cast<const std::uint8_t *>(file_contents.data());
            std::string plaintext(file_contents.size() - HEADER_SIZE, '\0');
            if (crypto_aead_unlock(reinterpret_cast<std::uint8_t *>(plaintext.data()), bytes + TAG_OFFSET, key.data(),
                                   bytes + NONCE_OFFSET, bytes, NONCE_OFFSET, bytes + HEADER_SIZE,
                                   plaintext.size()) != 0)
                return std::unexpected(decryption_error(method, "wrong key, or the file was changed or damaged"));

            logcoe::debug(std::format("{}: decrypted {} bytes", method, plaintext.size()));
            return plaintext;
        }
#else
        std::expected<std::string, error> encrypt(const std::string &, const encryption_key &, std::string_view method)
        {
            return std::unexpected(make_error(
                error_code::encryption_failure,
                std::format("{}: can't encrypt, DATACOE_ENCRYPTION is OFF. Set it to ON to enable encryption",
                            method)));
        }

        std::expected<std::string, error> decrypt(const std::string &file_contents,
                                                  const encryption_key &,
                                                  std::string_view method)
        {
            if (!is_encrypted(file_contents)) return std::unexpected(plain_file_error(method));

            return std::unexpected(make_error(
                error_code::decryption_failure,
                std::format("{}: file is encrypted, but DATACOE_ENCRYPTION is OFF. Set it to ON to read it", method)));
        }
#endif
    } // namespace internal
} // namespace datacoe
