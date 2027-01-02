#include <datacoe/utils/error.hpp>
#include <datacoe/utils/fail_point.hpp>
#include <datacoe/utils/io.hpp>
#include <support/test_support.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <cstddef>
#include <filesystem>
#include <format>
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
    constexpr std::string_view DELETE_SAVE = "datacoe::delete_save()";

    [[nodiscard]] std::filesystem::path next_temp_file(const std::filesystem::path &path)
    {
        {
            const fail_point_guard flush_guard(internal::fail_point::flush_file);
            const fail_point_guard remove_guard(internal::fail_point::remove_temp);
            expect_error(internal::write_file(path, "probe", SAVE), error_code::file_write_failure);
        }

        const auto found = temp_files(path);
        if (found.size() != 1) return {};
        std::error_code ec;
        std::filesystem::remove(found.front(), ec);

        constexpr std::size_t RANDOM_SIZE = 8;
        const auto token = found.front().filename().string().substr(path.filename().string().size() + 1);
        const auto counter = std::stoull(token.substr(RANDOM_SIZE));
        auto next = path;
        next += std::format(".{}{}.datacoe.tmp", token.substr(0, RANDOM_SIZE), counter + 1);
        return next;
    }
} // namespace

//==============================================================================
//                   IoTests - internal I/O layer tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(IoTests, "Internal file I/O tests");

class IoTests : public ::testing::Test
{
protected:
    temp_dir m_dir;
};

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

// The folder can be written to but not opened, so only the folder flush fails
TEST_F(IoTests, WriteFileUnreadableDirectory)
{
    const auto dir = m_dir / "write_only";
    std::error_code ec;
    std::filesystem::create_directory(dir, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto path = dir / "save.json";
    {
        permission_guard guard(dir, std::filesystem::perms::owner_write | std::filesystem::perms::owner_exec);
        if (guard.error()) GTEST_SKIP() << "could not change permissions: " << guard.error().message();
        static_cast<void>(std::filesystem::directory_iterator(dir, ec));
        if (!ec) GTEST_SKIP() << "permissions are not enforced";

        const auto result = internal::write_file(path, "data", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;
    }

    EXPECT_EQ(read_text(path), "data");
    EXPECT_TRUE(temp_files(path).empty());
}

TEST_F(IoTests, WriteFileExistingTempName)
{
    // Test 1: a file with the temp name is left alone, and the save after it works
    {
        const auto path = m_dir / "planted.json";
        const auto planted = next_temp_file(path);
        ASSERT_FALSE(planted.empty());
        write_text(planted, "planted");

        expect_error(internal::write_file(path, "new", SAVE), error_code::file_write_failure);
        EXPECT_FALSE(std::filesystem::exists(path));
        EXPECT_EQ(read_text(planted), "planted");

        const auto result = internal::write_file(path, "new", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(read_text(path), "new");
        EXPECT_EQ(read_text(planted), "planted");
    }

#ifndef _WIN32
    // Test 2: a symlink with the temp name is not followed
    {
        const auto path = m_dir / "linked.json";
        const auto victim = m_dir / "victim.txt";
        write_text(victim, "victim");
        const auto planted = next_temp_file(path);
        ASSERT_FALSE(planted.empty());
        std::error_code ec;
        std::filesystem::create_symlink(victim, planted, ec);
        ASSERT_FALSE(ec) << ec.message();

        expect_error(internal::write_file(path, "new", SAVE), error_code::file_write_failure);
        EXPECT_FALSE(std::filesystem::exists(path));
        EXPECT_EQ(read_text(victim), "victim");
        EXPECT_TRUE(std::filesystem::is_symlink(planted));

        const auto result = internal::write_file(path, "new", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(read_text(path), "new");
        EXPECT_EQ(read_text(victim), "victim");
    }
#endif
}

#ifndef _WIN32
TEST_F(IoTests, WriteFilePermissions)
{
    // Test 1: a new save has the permissions of any other new file
    {
        const auto path = m_dir / "save.json";
        const auto reference = m_dir / "reference.json";
        write_text(reference, "data");

        const auto result = internal::write_file(path, "data", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(std::filesystem::status(path).permissions(), std::filesystem::status(reference).permissions());
    }
}

// The write goes past the file size limit, so writing the temp file fails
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
//                                 delete_file
//==============================================================================

TEST_F(IoTests, DeleteFile)
{
    // Test 1: the file is gone, a second delete doesn't find it
    {
        const auto path = m_dir / "save.json";
        write_text(path, "data");

        const auto result = internal::delete_file(path, DELETE_SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_FALSE(std::filesystem::exists(path));

        expect_error(internal::delete_file(path, DELETE_SAVE), error_code::file_not_found);
    }

    // Test 2: missing parent directory
    expect_error(internal::delete_file(m_dir / "missing_dir" / "save.json", DELETE_SAVE), error_code::file_not_found);

    // Test 3: empty path and path without a file name
    expect_error(internal::delete_file(std::filesystem::path(), DELETE_SAVE), error_code::invalid_argument);
    expect_error(internal::delete_file(m_dir.path() / ".", DELETE_SAVE), error_code::invalid_argument);

    // Test 4: a directory is left alone, even an empty one
    {
        const auto path = m_dir / "folder";
        std::error_code ec;
        std::filesystem::create_directory(path, ec);
        ASSERT_FALSE(ec) << ec.message();

        expect_error(internal::delete_file(path, DELETE_SAVE), error_code::file_write_failure);
        EXPECT_TRUE(std::filesystem::is_directory(path));
    }

    // Test 5: an exception is an error and the file stays
    {
        const auto path = m_dir / "kept.json";
        write_text(path, "data");

        const fail_point_guard guard(internal::fail_point::delete_file);
        expect_error(internal::delete_file(path, DELETE_SAVE), error_code::file_write_failure);
        EXPECT_EQ(read_text(path), "data");
    }
}

TEST_F(IoTests, DeleteFileReadOnlyDirectory)
{
    const auto dir = m_dir / "read_only";
    std::error_code ec;
    std::filesystem::create_directory(dir, ec);
    ASSERT_FALSE(ec) << ec.message();

    const auto path = dir / "save.json";
    write_text(path, "data");

    permission_guard guard(dir, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    if (guard.error()) GTEST_SKIP() << "could not change permissions: " << guard.error().message();
    if (std::ofstream(dir / "probe").is_open()) GTEST_SKIP() << "permissions are not enforced";

    expect_error(internal::delete_file(path, DELETE_SAVE), error_code::file_write_failure);
    EXPECT_EQ(read_text(path), "data");
}

// The parent has no search permission, so the status check fails
TEST_F(IoTests, DeleteFileUnsearchableParent)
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

    expect_error(internal::delete_file(path, DELETE_SAVE), error_code::file_write_failure);
}

//==============================================================================
//                                 is_too_deep
//==============================================================================

TEST_F(IoTests, IsTooDeep)
{
    // Test 1: the limit itself is allowed, for arrays and objects
    {
        EXPECT_FALSE(internal::is_too_deep(std::string(100, '[')));
        EXPECT_TRUE(internal::is_too_deep(std::string(101, '[')));
        EXPECT_FALSE(internal::is_too_deep(std::string(100, '{')));
        EXPECT_TRUE(internal::is_too_deep(std::string(101, '{')));
    }

    // Test 2: closed levels don't count
    {
        std::string text;
        for (int i = 0; i < 101; ++i)
            text += "[]{}";
        EXPECT_FALSE(internal::is_too_deep(text));
    }

    // Test 3: brackets in strings don't count, also after an escaped quote
    {
        const std::string brackets(101, '[');
        EXPECT_FALSE(internal::is_too_deep("\"" + brackets + "\""));
        EXPECT_FALSE(internal::is_too_deep("\"\\\"" + brackets + "\""));
        EXPECT_TRUE(internal::is_too_deep("\"\\\\\"" + brackets));
    }
}

//==============================================================================
//                                 Fail points
//==============================================================================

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

TEST_F(IoTests, WriteFileFlushFailure)
{
    const auto path = m_dir / "save.json";
    write_text(path, "old");

    // Test 1: the temp file can't be flushed, the old save stays
    {
        const fail_point_guard guard(internal::fail_point::flush_file);
        expect_error(internal::write_file(path, "new", SAVE), error_code::file_write_failure);

        EXPECT_EQ(read_text(path), "old");
        EXPECT_TRUE(temp_files(path).empty());
    }

    // Test 2: the folder can't be flushed, the new save is already in place so it still counts
    {
        const fail_point_guard guard(internal::fail_point::flush_folder);
        const auto result = internal::write_file(path, "new", SAVE);
        ASSERT_TRUE(result.has_value()) << result.error().message;

        EXPECT_EQ(read_text(path), "new");
        EXPECT_TRUE(temp_files(path).empty());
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
