#include <datacoe/encryption_key.hpp>
#include <datacoe/utils/crypto.hpp>
#include <datacoe/utils/error.hpp>
#include <datacoe/utils/fail_point.hpp>
#include <datacoe/utils/random.hpp>
#include <datacoe_config.hpp>
#include <support/test_support.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

using namespace datacoe;
using namespace test_utils;

namespace
{
    constexpr std::string_view SAVE = "datacoe::save()";
    constexpr std::string_view LOAD = "datacoe::load()";

    constexpr std::size_t HEADER_SIZE = 48;
    constexpr std::size_t VERSION_OFFSET = 7;
    constexpr std::size_t NONCE_OFFSET = 8;
    constexpr std::size_t NONCE_SIZE = 24;

    void expect_decryption_failure(const std::string &contents, const encryption_key &key, std::string_view reason)
    {
        const auto result = internal::decrypt(contents, key, LOAD);
        expect_error(result, error_code::decryption_failure);
        ASSERT_FALSE(result.has_value());
        EXPECT_TRUE(result.error().message.contains(reason)) << result.error().message;
    }
} // namespace

//==============================================================================
//               CryptoTests - encryption with a key, random bytes
//==============================================================================

TESTCOE_DESCRIBE_SUITE(CryptoTests, "Encryption with a key and OS random bytes tests");

class CryptoTests : public ::testing::Test
{
};

//==============================================================================
//                                is_encrypted
//==============================================================================

TEST_F(CryptoTests, IsEncrypted)
{
    // Test 1: plain JSON
    EXPECT_FALSE(internal::is_encrypted(GOLDEN_PLAIN_JSON));

    // Test 2: the magic alone is enough, also with encryption OFF
    EXPECT_TRUE(internal::is_encrypted(ENCRYPTED_PREFIX));

    // Test 3: same length as the magic but different text
    EXPECT_FALSE(internal::is_encrypted("DATACOX"));

    // Test 4: empty contents
    EXPECT_FALSE(internal::is_encrypted(""));

    // Test 5: shorter than the magic
    EXPECT_FALSE(internal::is_encrypted("DATACO"));

    // Test 6: a save from the first datacoe format
    EXPECT_TRUE(internal::is_encrypted(GOLDEN_ENCRYPTED_SAVE));
}

//==============================================================================
//                              encrypt and decrypt
//==============================================================================

TEST_F(CryptoTests, RoundTrip)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    // Test 1: different kinds of text come back, 48 bytes of header in front
    {
        const std::string texts[] = {
            "",
            "short text",
            std::string(10 * 1024, 'a'),
            "h\xc3\xa9llo w\xc3\xb6rld \xe2\x82\xac",
            std::string("zero\0byte", 9),
        };

        for (const auto &text : texts)
        {
            const auto encrypted = internal::encrypt(text, TEST_KEY, SAVE);
            ASSERT_TRUE(encrypted.has_value()) << encrypted.error().message;
            EXPECT_EQ(encrypted->size(), text.size() + HEADER_SIZE);
            EXPECT_TRUE(encrypted->starts_with("DATACOE\x01"));
            EXPECT_TRUE(internal::is_encrypted(*encrypted));

            const auto decrypted = internal::decrypt(*encrypted, TEST_KEY, LOAD);
            ASSERT_TRUE(decrypted.has_value()) << decrypted.error().message;
            EXPECT_EQ(*decrypted, text);
        }
    }

    // Test 2: the same text twice gives different files
    {
        const auto first = internal::encrypt("same text", TEST_KEY, SAVE);
        const auto second = internal::encrypt("same text", TEST_KEY, SAVE);
        ASSERT_TRUE(first.has_value()) << first.error().message;
        ASSERT_TRUE(second.has_value()) << second.error().message;

        EXPECT_NE(*first, *second);
    }

    // Test 3: every nonce byte changes between saves, a partly random nonce would soon repeat
    {
        const auto first = internal::encrypt("same text", TEST_KEY, SAVE);
        ASSERT_TRUE(first.has_value()) << first.error().message;

        std::array<bool, NONCE_SIZE> changed{};
        for (int save = 1; save < 32; ++save)
        {
            const auto other = internal::encrypt("same text", TEST_KEY, SAVE);
            ASSERT_TRUE(other.has_value()) << other.error().message;

            for (std::size_t i = 0; i < NONCE_SIZE; ++i)
                if ((*other)[NONCE_OFFSET + i] != (*first)[NONCE_OFFSET + i]) changed[i] = true;
        }

        for (std::size_t i = 0; i < NONCE_SIZE; ++i)
            EXPECT_TRUE(changed[i]) << "nonce byte " << i;
    }
}

TEST_F(CryptoTests, Keys)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    const auto encrypted = internal::encrypt("text", TEST_KEY, SAVE);
    ASSERT_TRUE(encrypted.has_value()) << encrypted.error().message;

    // Test 1: another key
    expect_decryption_failure(*encrypted, OTHER_KEY, "wrong key");

    // Test 2: one wrong bit anywhere in the key
    for (std::size_t i = 0; i < TEST_KEY.size(); ++i)
    {
        SCOPED_TRACE(i);
        auto key = TEST_KEY;
        key[i] ^= 1;
        expect_decryption_failure(*encrypted, key, "wrong key");
    }

    // Test 3: an all-zero key
    expect_error(internal::encrypt("text", encryption_key{}, SAVE), error_code::invalid_argument);
    expect_error(internal::decrypt(*encrypted, encryption_key{}, LOAD), error_code::invalid_argument);
}

TEST_F(CryptoTests, ChangedFile)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    const auto encrypted = internal::encrypt("some text", TEST_KEY, SAVE);
    ASSERT_TRUE(encrypted.has_value()) << encrypted.error().message;

    // Without the whole magic the file doesn't count as encrypted
    const auto expected_code = [](std::size_t position)
    { return position < VERSION_OFFSET ? error_code::encryption_mismatch : error_code::decryption_failure; };

    // Test 1: one changed bit in any byte
    for (std::size_t i = 0; i < encrypted->size(); ++i)
    {
        SCOPED_TRACE(i);
        auto changed = *encrypted;
        changed[i] ^= 1;
        expect_error(internal::decrypt(changed, TEST_KEY, LOAD), expected_code(i));
    }

    // Test 2: cut at any length
    for (std::size_t size = 0; size < encrypted->size(); ++size)
    {
        SCOPED_TRACE(size);
        expect_error(internal::decrypt(encrypted->substr(0, size), TEST_KEY, LOAD), expected_code(size));
    }

    // Test 3: an extra byte at the end
    expect_decryption_failure(*encrypted + 'x', TEST_KEY, "wrong key");

    // Test 4: a plain file
    expect_error(internal::decrypt(GOLDEN_PLAIN_JSON, TEST_KEY, LOAD), error_code::encryption_mismatch);

    // Test 5: a cut header has its own message
    expect_decryption_failure(encrypted->substr(0, HEADER_SIZE - 1), TEST_KEY, "too short");
}

TEST_F(CryptoTests, UnsupportedVersion)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    // Test 1: a version that doesn't exist
    {
        auto encrypted = internal::encrypt("text", TEST_KEY, SAVE);
        ASSERT_TRUE(encrypted.has_value()) << encrypted.error().message;

        (*encrypted)[VERSION_OFFSET] = 2;
        expect_decryption_failure(*encrypted, TEST_KEY, "unsupported encrypted save version");
    }

    // Test 2: a save from the first datacoe format
    expect_decryption_failure(GOLDEN_ENCRYPTED_SAVE, TEST_KEY, "unsupported encrypted save version");
}

// The bytes were created with a different library, libsodium 1.0.22 (XChaCha20-Poly1305), not with our encrypt().
// A mistake in the format can't hide by being the same in encrypt() and decrypt().
TEST_F(CryptoTests, GoldenFile)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    constexpr std::uint8_t GOLDEN_BYTES[] = {
        0x44, 0x41, 0x54, 0x41, 0x43, 0x4F, 0x45, 0x01, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8,
        0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0x53, 0x32,
        0x84, 0x03, 0x33, 0x82, 0xD9, 0x96, 0xBD, 0xB2, 0x10, 0xB6, 0x62, 0x68, 0x15, 0x2B, 0xFF, 0x10, 0xED,
        0x76, 0xC4, 0x9A, 0xF4, 0x42, 0xCF, 0x7E, 0x6E, 0xDA, 0x14, 0x58, 0xAE, 0x16, 0xC5, 0x62, 0x09, 0xE8,
        0x4C, 0x5A, 0x74, 0xA7, 0x80, 0x0D, 0xE4, 0x66, 0x80, 0x4D, 0xC7, 0xB9, 0x31, 0xB0, 0xCF,
    };

    // Test 1: a version 1 file still decrypts
    const std::string golden(std::begin(GOLDEN_BYTES), std::end(GOLDEN_BYTES));
    const auto decrypted = internal::decrypt(golden, TEST_KEY, LOAD);
    ASSERT_TRUE(decrypted.has_value()) << decrypted.error().message;
    EXPECT_EQ(*decrypted, GOLDEN_PLAIN_JSON);
}

TEST_F(CryptoTests, EncryptionOff)
{
    if constexpr (DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION OFF";

    // Test 1: both fail and name the option, whatever the key is. A plain file is still a mismatch
    for (const auto &key : {TEST_KEY, encryption_key{}})
    {
        const auto encrypted = internal::encrypt("text", key, SAVE);
        expect_error(encrypted, error_code::encryption_failure);
        ASSERT_FALSE(encrypted.has_value());
        EXPECT_TRUE(encrypted.error().message.contains("DATACOE_ENCRYPTION"));

        expect_decryption_failure(ENCRYPTED_PREFIX, key, "DATACOE_ENCRYPTION");
        expect_error(internal::decrypt(GOLDEN_PLAIN_JSON, key, LOAD), error_code::encryption_mismatch);
    }
}

//==============================================================================
//                                 random_bytes
//==============================================================================

TEST_F(CryptoTests, RandomBytes)
{
    // Test 1: two calls give different bytes
    {
        std::array<std::uint8_t, 24> first{};
        std::array<std::uint8_t, 24> second{};
        ASSERT_TRUE(internal::random_bytes(first));
        ASSERT_TRUE(internal::random_bytes(second));

        EXPECT_NE(first, second);
    }

    // Test 2: a failed OS call fails the encryption
    if constexpr (DATACOE_ENCRYPTION)
    {
        const fail_point_guard guard(internal::fail_point::random_bytes);
        expect_error(internal::encrypt("text", TEST_KEY, SAVE), error_code::encryption_failure);
    }
}
