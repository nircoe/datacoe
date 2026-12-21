#include <datacoe/utils/error.hpp>
#include <datacoe/utils/io.hpp>
#include <datacoe_config.hpp>
#include <support/test_support.hpp>
#include <gtest/gtest.h>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

using namespace datacoe;
using namespace test_utils;

namespace
{
    constexpr std::string_view SAVE = "datacoe::save()";
    constexpr std::string_view LOAD = "datacoe::load()";

    // Puts the current directory back on scope exit
    class current_path_guard
    {
        std::filesystem::path m_old = std::filesystem::current_path();
        std::error_code m_ec;

    public:
        explicit current_path_guard(const std::filesystem::path &path) { std::filesystem::current_path(path, m_ec); }

        current_path_guard(const current_path_guard &) = delete;
        current_path_guard &operator=(const current_path_guard &) = delete;

        ~current_path_guard()
        {
            std::error_code ec;
            std::filesystem::current_path(m_old, ec);
        }

        const std::error_code &error() const noexcept { return m_ec; }
    };
} // namespace

//==============================================================================
//                   IoTests - internal I/O layer tests
//==============================================================================

class IoTests : public ::testing::Test
{
protected:
    temp_dir m_dir;
};

//==============================================================================
//                                is_encrypted
//==============================================================================

TEST_F(IoTests, IsEncrypted)
{
    // Test 1: plain JSON
    EXPECT_FALSE(internal::is_encrypted(GOLDEN_PLAIN_JSON));

    // Test 2: the prefix alone is enough, no CryptoPP involved
    EXPECT_TRUE(internal::is_encrypted(ENCRYPTED_PREFIX));

    // Test 3: same length as the prefix but different text
    EXPECT_FALSE(internal::is_encrypted("DATACOE_ENCRYPTEX"));

    // Test 4: empty contents
    EXPECT_FALSE(internal::is_encrypted(""));

    // Test 5: shorter than the prefix
    EXPECT_FALSE(internal::is_encrypted("DATACOE"));
}

TEST_F(IoTests, IsEncryptedOnEncryptOutput)
{
    if constexpr (!DATACOE_ENABLE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENABLE_ENCRYPTION";

    // Test 1: output of encrypt()
    {
        const auto encrypted = internal::encrypt("{}", SAVE);
        ASSERT_TRUE(encrypted.has_value()) << encrypted.error().message;
        EXPECT_TRUE(internal::is_encrypted(*encrypted));
    }
}

//==============================================================================
//                              encrypt and decrypt
//==============================================================================

TEST_F(IoTests, EncryptDecrypt)
{
    if constexpr (!DATACOE_ENABLE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENABLE_ENCRYPTION";

    // Test 1: round trip for different kinds of text
    {
        std::string long_text;
        for (std::size_t i = 0; i < 10 * 1024; ++i)
            long_text.push_back(static_cast<char>('a' + i % 26));

        const std::string texts[] = {
            "short text",         "",        std::string(16, 'a'),
            std::string(17, 'b'), long_text, "h\xc3\xa9llo w\xc3\xb6rld \xe2\x82\xac",
        };

        for (const auto &text : texts)
        {
            const auto encrypted = internal::encrypt(text, SAVE);
            ASSERT_TRUE(encrypted.has_value()) << encrypted.error().message;
            EXPECT_TRUE(encrypted->starts_with(ENCRYPTED_PREFIX));

            const auto decrypted = internal::decrypt(*encrypted, LOAD);
            ASSERT_TRUE(decrypted.has_value()) << decrypted.error().message;
            EXPECT_EQ(*decrypted, text);
        }
    }

    // Test 2: random IV, same plaintext gives different output
    {
        const auto first = internal::encrypt("same text", SAVE);
        const auto second = internal::encrypt("same text", SAVE);
        ASSERT_TRUE(first.has_value()) << first.error().message;
        ASSERT_TRUE(second.has_value()) << second.error().message;

        EXPECT_NE(*first, *second);
    }

    // Test 3: no prefix
    expect_error(internal::decrypt("not encrypted at all", LOAD), error_code::decryption_failure);

    // Test 4: prefix plus garbage
    expect_error(internal::decrypt("DATACOE_ENCRYPTED!!! garbage !!!", LOAD), error_code::decryption_failure);

    // Test 5: valid base64 but shorter than one block ("abcdefgh")
    expect_error(internal::decrypt("DATACOE_ENCRYPTEDYWJjZGVmZ2g=", LOAD), error_code::decryption_failure);

    // Test 6: valid base64 of exactly one block, no ciphertext left ("0123456789abcdef")
    expect_error(internal::decrypt("DATACOE_ENCRYPTEDMDEyMzQ1Njc4OWFiY2RlZg==", LOAD), error_code::decryption_failure);

    // Test 7: valid base64 of 40 bytes, the ciphertext part is not a multiple of the block size
    expect_error(internal::decrypt("DATACOE_ENCRYPTEDeHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eA==", LOAD),
                 error_code::decryption_failure);
}

TEST_F(IoTests, GoldenOldSave)
{
    if constexpr (!DATACOE_ENABLE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENABLE_ENCRYPTION";

    // Test 1: a save from the first datacoe format still decrypts
    const auto decrypted = internal::decrypt(GOLDEN_ENCRYPTED_SAVE, LOAD);
    ASSERT_TRUE(decrypted.has_value()) << decrypted.error().message;
    EXPECT_EQ(*decrypted, GOLDEN_PLAIN_JSON);
}

//==============================================================================
//                                  read_file
//==============================================================================

TEST_F(IoTests, ReadFile)
{
    // Test 1: binary round trip, newlines, a NUL and high bytes stay as they are
    {
        std::string bytes = "line1\nline2\r\nnul";
        bytes.push_back('\0');
        bytes += "high\xff\xfe\x80";

        const auto path = m_dir / "binary.dat";
        write_text(path, bytes);

        const auto result = internal::read_file(path, LOAD);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(*result, bytes);
    }

    // Test 2: empty file
    {
        const auto path = m_dir / "empty.dat";
        write_text(path, "");

        const auto result = internal::read_file(path, LOAD);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_TRUE(result->empty());
    }

    // Test 3: nonexistent file
    expect_error(internal::read_file(m_dir / "missing.dat", LOAD), error_code::file_not_found);

    // Test 4: directory
    expect_error(internal::read_file(m_dir.path(), LOAD), error_code::file_read_failure);

    // Test 5: empty path
    expect_error(internal::read_file(std::filesystem::path(), LOAD), error_code::invalid_argument);
}

TEST_F(IoTests, ReadFileUnreadableFile)
{
    const auto path = m_dir / "locked.dat";
    write_text(path, "data");

    permission_guard guard(path, std::filesystem::perms::none);
    if (guard.error()) GTEST_SKIP() << "could not change permissions: " << guard.error().message();
    if (std::ifstream(path, std::ios::binary).is_open()) GTEST_SKIP() << "permissions are not enforced";

    expect_error(internal::read_file(path, LOAD), error_code::file_read_failure);
}

// The parent has no search permission, so the status check fails
TEST_F(IoTests, ReadFileUnsearchableParent)
{
    const auto dir = m_dir / "locked_dir";
    std::error_code ec;
    std::filesystem::create_directory(dir, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto path = dir / "save.dat";
    write_text(path, "data");

    permission_guard guard(dir, std::filesystem::perms::none);
    if (guard.error()) GTEST_SKIP() << "could not change permissions: " << guard.error().message();
    static_cast<void>(std::filesystem::status(path, ec));
    if (!ec) GTEST_SKIP() << "permissions are not enforced";

    expect_error(internal::read_file(path, LOAD), error_code::file_read_failure);
}

// Linux reports these files with a size the read doesn't match
TEST_F(IoTests, ReadFileTellgFails)
{
#ifdef __linux__
    const std::filesystem::path path = "/proc/self/status";
    if (!std::filesystem::exists(path)) GTEST_SKIP() << "no /proc";

    const auto result = internal::read_file(path, LOAD);
    if (result.has_value()) GTEST_SKIP() << "the size is reported correctly";
    expect_error(result, error_code::file_read_failure);
#else
    GTEST_SKIP() << "Linux only";
#endif
}

TEST_F(IoTests, ReadFileShorterThanReportedSize)
{
#ifdef __linux__
    const std::filesystem::path path = "/sys/devices/system/cpu/online";
    if (!std::filesystem::exists(path)) GTEST_SKIP() << "no /sys cpu file";

    const auto result = internal::read_file(path, LOAD);
    if (result.has_value()) GTEST_SKIP() << "the size is reported correctly";
    expect_error(result, error_code::file_read_failure);
#else
    GTEST_SKIP() << "Linux only";
#endif
}

//==============================================================================
//                                  write_file
//==============================================================================

TEST_F(IoTests, WriteFile)
{
    // Test 1: creates the file with the exact contents and leaves no temp file
    {
        const auto path = m_dir / "save.json";
        const std::string contents = "first\r\n\xff";

        const auto result = internal::write_file(path, contents, SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;

        EXPECT_EQ(read_text(path), contents);
        EXPECT_TRUE(temp_files(path).empty());
    }

    // Test 2: overwrites an existing file
    {
        const auto path = m_dir / "overwrite.json";
        write_text(path, "a much longer old content");

        const auto result = internal::write_file(path, "new", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;

        EXPECT_EQ(read_text(path), "new");
        EXPECT_TRUE(temp_files(path).empty());
    }

    // Test 3: empty contents
    {
        const auto path = m_dir / "empty.json";

        const auto result = internal::write_file(path, "", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;

        EXPECT_TRUE(std::filesystem::exists(path));
        EXPECT_TRUE(read_text(path).empty());
    }

    // Test 4: empty path
    expect_error(internal::write_file(std::filesystem::path(), "data", SAVE), error_code::invalid_argument);

    // Test 5: path without a file name
    expect_error(internal::write_file(m_dir.path() / ".", "data", SAVE), error_code::invalid_argument);
    expect_error(internal::write_file(m_dir.path() / "..", "data", SAVE), error_code::invalid_argument);

    // Test 6: nonexistent directories are created, nested ones too
    {
        const auto path = m_dir / "missing_dir" / "nested" / "save.json";

        const auto result = internal::write_file(path, "data", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;

        EXPECT_EQ(read_text(path), "data");
        EXPECT_TRUE(temp_files(path).empty());
    }

    // Test 7: stray temp file from an earlier crash is ignored and stays
    {
        const auto path = m_dir / "stray.json";
        auto stray = path;
        stray += ".1234abcd0.datacoe.tmp";
        write_text(stray, "garbage from a crash");

        const auto result = internal::write_file(path, "fresh", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;

        EXPECT_EQ(read_text(path), "fresh");
        EXPECT_EQ(read_text(stray), "garbage from a crash");
        EXPECT_EQ(temp_files(path).size(), 1u);
    }
}

TEST_F(IoTests, WriteFileFailureKeepsExistingSave)
{
    std::error_code ec;

    // Test 1: the target is a directory, the rename fails and the temp file is removed
    {
        const auto path = m_dir / "blocked_target.json";
        std::filesystem::create_directory(path, ec);
        ASSERT_FALSE(ec) << ec.message();

        expect_error(internal::write_file(path, "new", SAVE), error_code::file_write_failure);

        EXPECT_TRUE(temp_files(path).empty());
        EXPECT_TRUE(std::filesystem::is_directory(path));
    }
}

TEST_F(IoTests, WriteFileReadOnlyDirectory)
{
    const auto dir = m_dir / "read_only";
    std::error_code ec;
    std::filesystem::create_directory(dir, ec);
    ASSERT_FALSE(ec) << ec.message();

    permission_guard guard(dir, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    if (guard.error()) GTEST_SKIP() << "could not change permissions: " << guard.error().message();
    if (std::ofstream(dir / "probe").is_open()) GTEST_SKIP() << "permissions are not enforced";

    const auto path = dir / "save.json";
    expect_error(internal::write_file(path, "data", SAVE), error_code::file_write_failure);

    EXPECT_FALSE(std::filesystem::exists(path, ec));
}

#ifndef _WIN32
// The write goes past the file size limit, so closing the temp file fails
TEST_F(IoTests, WriteFileSizeLimit)
{
    file_size_limit_guard guard(1024);
    if (!guard.active()) GTEST_SKIP() << "could not lower the file size limit";

    const auto path = m_dir / "big.json";
    expect_error(internal::write_file(path, std::string(100 * 1024, 'x'), SAVE), error_code::file_write_failure);

    EXPECT_FALSE(std::filesystem::exists(path));
    EXPECT_TRUE(temp_files(path).empty());
}
#endif

//==============================================================================
//                                 Fail points
//==============================================================================

TEST_F(IoTests, EncryptDecryptFailPoints)
{
    if constexpr (!DATACOE_ENABLE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENABLE_ENCRYPTION";

    // Test 1: encrypt fails
    {
        const fail_point_guard guard(internal::fail_point::encrypt);
        expect_error(internal::encrypt("text", SAVE), error_code::encryption_failure);
    }

    // Test 2: decrypt fails on a valid encrypted text
    {
        const fail_point_guard guard(internal::fail_point::decrypt);
        expect_error(internal::decrypt(GOLDEN_ENCRYPTED_SAVE, LOAD), error_code::decryption_failure);
    }

    // Test 3: both work again once the guards are gone
    {
        const auto encrypted = internal::encrypt("text", SAVE);
        ASSERT_TRUE(encrypted.has_value()) << encrypted.error().message;
        EXPECT_TRUE(internal::decrypt(*encrypted, LOAD).has_value());
    }
}

TEST_F(IoTests, ReadWriteExceptions)
{
    const auto path = m_dir / "save.json";
    write_text(path, "old");

    // Test 1: an exception in read_file is an error
    {
        const fail_point_guard guard(internal::fail_point::read_file);
        expect_error(internal::read_file(path, LOAD), error_code::file_read_failure);
    }

    // Test 2: an exception in write_file is an error and the old file stays
    {
        const fail_point_guard guard(internal::fail_point::write_file);
        expect_error(internal::write_file(path, "new", SAVE), error_code::file_write_failure);

        EXPECT_EQ(read_text(path), "old");
        EXPECT_TRUE(temp_files(path).empty());
    }

    // Test 3: an exception in path_text gives a placeholder
    {
        const fail_point_guard guard(internal::fail_point::path_text);
        EXPECT_EQ(internal::path_text(path), "<unprintable>");
    }
    EXPECT_EQ(internal::path_text(path), path.string());
}

TEST_F(IoTests, WriteFileRemoveTempFailure)
{
    // Test 1: the target is a directory so the rename fails, the temp file can't be removed. Still the write error
    {
        const auto path = m_dir / "blocked_target.json";
        std::error_code ec;
        std::filesystem::create_directory(path, ec);
        ASSERT_FALSE(ec) << ec.message();

        {
            const fail_point_guard guard(internal::fail_point::remove_temp);
            expect_error(internal::write_file(path, "new", SAVE), error_code::file_write_failure);
        }

        const auto stray = temp_files(path);
        EXPECT_EQ(stray.size(), 1u);
        for (const auto &file : stray)
            std::filesystem::remove(file, ec);
    }
}

TEST_F(IoTests, WriteFileBareFileName)
{
    // Test 1: no folder in the path, the file lands in the current directory
    {
        const current_path_guard guard(m_dir.path());
        if (guard.error()) GTEST_SKIP() << "could not change directory: " << guard.error().message();

        const auto result = internal::write_file("bare.json", "data", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;

        EXPECT_EQ(read_text(m_dir / "bare.json"), "data");
        EXPECT_TRUE(temp_files(m_dir / "bare.json").empty());
    }
}
