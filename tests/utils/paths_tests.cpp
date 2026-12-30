#include <datacoe/utils/paths.hpp>
#include <datacoe_config.hpp>
#include <support/test_support.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

#if DATACOE_LOGGING
    #include <logcoe.hpp>
#endif

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#else
    #include <cstdlib>
#endif

using namespace datacoe;
using namespace test_utils;

namespace
{
#if defined(_WIN32)
    constexpr const char *BASE_VARIABLE = "APPDATA";
    constexpr const char *BASE_SUFFIX = "";
#elif defined(__APPLE__)
    constexpr const char *BASE_VARIABLE = "HOME";
    constexpr const char *BASE_SUFFIX = "Library/Application Support";
#elif defined(__EMSCRIPTEN__)
    constexpr const char *BASE_VARIABLE = "XDG_DATA_HOME";
#else
    constexpr const char *BASE_VARIABLE = "XDG_DATA_HOME";
    constexpr const char *BASE_SUFFIX = "";
#endif

#ifdef _WIN32
    std::optional<std::filesystem::path> read_env(const std::filesystem::path &name)
    {
        const DWORD size = GetEnvironmentVariableW(name.c_str(), nullptr, 0);
        if (size == 0) return std::nullopt;

        std::wstring value(size, L'\0');
        const DWORD length = GetEnvironmentVariableW(name.c_str(), value.data(), static_cast<DWORD>(value.size()));
        value.resize(length);
        return value;
    }

    void write_env(const std::filesystem::path &name, const std::optional<std::filesystem::path> &value)
    {
        SetEnvironmentVariableW(name.c_str(), value ? value->c_str() : nullptr);
    }
#else
    std::optional<std::filesystem::path> read_env(const std::filesystem::path &name)
    {
        const char *value = std::getenv(name.c_str());
        if (!value) return std::nullopt;

        return value;
    }

    void write_env(const std::filesystem::path &name, const std::optional<std::filesystem::path> &value)
    {
        if (value)
            setenv(name.c_str(), value->c_str(), 1);
        else
            unsetenv(name.c_str());
    }
#endif

    class env_guard
    {
        std::filesystem::path m_name;
        std::optional<std::filesystem::path> m_old_value;

    public:
        env_guard(const char *name, const std::optional<std::filesystem::path> &value)
            : m_name(name), m_old_value(read_env(m_name))
        {
            write_env(m_name, value);
        }

        env_guard(const env_guard &) = delete;
        env_guard &operator=(const env_guard &) = delete;

        ~env_guard() { write_env(m_name, m_old_value); }
    };
} // namespace

//==============================================================================
//                 PathsTests - save location helper tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(PathsTests, "Save location helper tests");

class PathsTests : public ::testing::Test
{
protected:
    temp_dir m_dir;
};

//==============================================================================
//                                 Game Names
//==============================================================================

TEST_F(PathsTests, AcceptedGameNames)
{
    const env_guard base(BASE_VARIABLE, m_dir.path());

    // Test 1: every allowed kind of character
    for (const std::string_view name : {"Snake", "a", "My Game 2", "game_v1.5-beta", "Tom's Quest"})
    {
        const auto result = user_data_directory(name);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(result->filename(), name);
    }

    // Test 2: close to a reserved name but not one
    for (const std::string_view name : {"CONSOLE", "COM10", "COM", "LPT", "Nul2", "my.con", "COM-", "LPT_"})
    {
        const auto result = user_data_directory(name);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(result->filename(), name);
    }

    // Test 3: the longest allowed name
    {
        const std::string name(64, 'a');

        const auto result = user_data_directory(name);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(result->filename(), name);
    }
}

TEST_F(PathsTests, RejectedGameNames)
{
    const env_guard base(BASE_VARIABLE, m_dir.path());

    const auto expect_rejected = [](std::string_view name)
    {
        const auto result = user_data_directory(name);

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::invalid_argument)) << name;
        EXPECT_TRUE(result.error().message.starts_with("datacoe::user_data_directory()"));
        EXPECT_NE(result.error().message.find(name), std::string::npos) << name;
    };

    // Test 1: empty
    expect_rejected("");

    // Test 2: characters outside the allowed set
    for (const std::string_view name :
         {"a/b", "a\\b", "a:b", "a*b", "a?b", "a\"b", "a\tb", "a\nb", "a@b", "a[b", "a{b", "caf\xc3\xa9"})
        expect_rejected(name);
    expect_rejected(std::string_view("a\0b", 3));

    // Test 3: leading or trailing dot or space
    for (const std::string_view name : {".", "..", ".hidden", "game.", " game", "game "})
        expect_rejected(name);

    // Test 4: Windows reserved names, any case and with an extension
    for (const std::string_view name :
         {"CON", "con", "Prn", "aUx", "NUL", "Nul.save", "COM0", "COM1", "lpt9", "CON .txt", "con.a.b"})
        expect_rejected(name);

    // Test 5: longer than 64 characters
    expect_rejected(std::string(65, 'a'));
    expect_rejected(std::string(300, 'a'));
}

//==============================================================================
//                            user_data_directory
//==============================================================================

#ifndef __EMSCRIPTEN__
TEST_F(PathsTests, EnvironmentWins)
{
    const env_guard base(BASE_VARIABLE, m_dir.path());

    // Test 1: the path comes from the variable and nothing is created
    {
        const auto result = user_data_directory("Snake");
        ASSERT_TRUE(result.has_value()) << result.error().message;

        EXPECT_EQ(*result, m_dir.path() / BASE_SUFFIX / "Snake");
        EXPECT_FALSE(std::filesystem::exists(*result));
        EXPECT_TRUE(std::filesystem::is_empty(m_dir.path()));
    }
}
#else
TEST_F(PathsTests, WebDataDirectory)
{
    // Test 1: the same folder whatever the environment says, and nothing is created
    for (const auto &value :
         {std::optional<std::filesystem::path>(), std::optional<std::filesystem::path>(""),
          std::optional<std::filesystem::path>("relative/dir"), std::optional<std::filesystem::path>(m_dir.path())})
    {
        const env_guard data_home("XDG_DATA_HOME", value);
        const env_guard home("HOME", value);

        const auto result = user_data_directory("Snake");
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(*result, "/datacoe/Snake");
        EXPECT_FALSE(std::filesystem::exists(*result));
    }
}
#endif

#ifdef __linux__
TEST_F(PathsTests, XdgDataHomeAndHome)
{
    const env_guard home("HOME", m_dir / "home");

    // Test 1: XDG_DATA_HOME goes before HOME
    {
        const env_guard data_home("XDG_DATA_HOME", m_dir / "xdg");

        const auto result = user_data_directory("Snake");
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(*result, m_dir / "xdg" / "Snake");
    }

    // Test 2: unset, empty or relative XDG_DATA_HOME falls back to HOME
    for (const auto &value : {std::optional<std::filesystem::path>(), std::optional<std::filesystem::path>(""),
                              std::optional<std::filesystem::path>("relative/dir")})
    {
        const env_guard data_home("XDG_DATA_HOME", value);

        const auto result = user_data_directory("Snake");
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(*result, m_dir / "home" / ".local/share/Snake");
    }

    #if DATACOE_LOGGING
    // Test 3: a relative XDG_DATA_HOME is logged even when HOME is fine
    {
        const env_guard data_home("XDG_DATA_HOME", "relative/dir");
        std::ostringstream output;
        logcoe::initialize(logcoe::LogLevel::WARNING);
        logcoe::setConsoleOutput(output);

        const auto result = user_data_directory("Snake");
        logcoe::shutdown();

        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_NE(output.str().find("XDG_DATA_HOME is not an absolute path"), std::string::npos) << output.str();
    }
    #endif
}
#endif

TEST_F(PathsTests, OsLookup)
{
    // Needs a passwd entry for the uid, some containers don't have one
    const auto expect_absolute = [](const std::optional<std::filesystem::path> &value)
    {
        const env_guard base(BASE_VARIABLE, value);
        const env_guard home("HOME", value);

        const auto result = user_data_directory("Snake");
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_TRUE(result->is_absolute()) << *result;
        EXPECT_EQ(result->filename(), "Snake");
    };

    // Test 1: unset variables
    expect_absolute(std::nullopt);

    // Test 2: empty variables
    expect_absolute("");

    // Test 3: relative variables
    expect_absolute("relative/dir");
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
TEST_F(PathsTests, HomeLookupFailure)
{
    // Test 1: no HOME, no XDG_DATA_HOME and the passwd lookup fails
    {
        const env_guard data_home("XDG_DATA_HOME", std::nullopt);
        const env_guard home("HOME", std::nullopt);
        const fail_point_guard guard(internal::fail_point::home_lookup);

        expect_error(user_data_directory("Game"), error_code::path_resolution_failure);
    }
}
#endif

#ifndef __EMSCRIPTEN__
//==============================================================================
//                            executable_directory
//==============================================================================

TEST_F(PathsTests, ExecutableDirectory)
{
    // Test 1: the folder of the test executable
    {
        const auto result = executable_directory();
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_TRUE(result->is_absolute());

        std::error_code ec;
        EXPECT_TRUE(std::filesystem::equivalent(*result, DATACOE_TEST_EXE_DIR, ec)) << *result << " " << ec.message();
    }
}

//==============================================================================
//                                resolve_path
//==============================================================================

TEST_F(PathsTests, ResolvePath)
{
    const auto directory = executable_directory();
    ASSERT_TRUE(directory.has_value()) << directory.error().message;

    const auto expect_resolved = [](const std::filesystem::path &relative, const std::filesystem::path &expected)
    {
        const auto result = resolve_path(relative);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(*result, expected);
    };

    // Test 1: relative paths land next to the executable, nothing is created
    {
        expect_resolved("save.json", *directory / "save.json");
        expect_resolved("datacoe_missing_dir/save.json", *directory / "datacoe_missing_dir" / "save.json");
        EXPECT_FALSE(std::filesystem::exists(*directory / "datacoe_missing_dir"));
    }

    // Test 2: dots that stay inside the folder
    {
        expect_resolved("./a", *directory / "a");
        expect_resolved("a/../b", *directory / "b");
        expect_resolved("..a", *directory / "..a");
    }

    // Test 3: a path that normalizes to "." is the folder itself
    {
        expect_resolved(".", *directory);
        expect_resolved("a/..", *directory);
    }

    // Test 4: empty, absolute and escaping paths
    {
        for (const char *relative : {"", "..", "../save.json", "a/../..", "a/../../b", "/save.json"})
            expect_error(resolve_path(relative), error_code::invalid_argument);

        expect_error(resolve_path(m_dir.path()), error_code::invalid_argument);
    }

    #ifdef _WIN32
    // Test 5: a drive or a root alone is rejected too
    {
        for (const char *relative : {"C:save.json", "C:\\save.json", "\\save.json", "..\\save.json"})
            expect_error(resolve_path(relative), error_code::invalid_argument);
    }
    #endif

    // Test 6: the message names the function
    {
        const auto result = resolve_path("..");
        ASSERT_FALSE(result.has_value());
        EXPECT_TRUE(result.error().message.starts_with("datacoe::resolve_path()"));
    }
}

//==============================================================================
//                           executable path failure
//==============================================================================

TEST_F(PathsTests, ExecutablePathFailure)
{
    const fail_point_guard guard(internal::fail_point::executable_path);

    // Test 1: executable_directory
    expect_error(executable_directory(), error_code::path_resolution_failure);

    // Test 2: resolve_path, with a plain path and with a path that normalizes to "."
    expect_error(resolve_path("a/b"), error_code::path_resolution_failure);
    expect_error(resolve_path("."), error_code::path_resolution_failure);
}
#else
//==============================================================================
//                             executable helpers
//==============================================================================

TEST_F(PathsTests, WebExecutableHelpers)
{
    // Test 1: there is no executable folder on the web
    expect_error(executable_directory(), error_code::unsupported_platform);
    expect_error(resolve_path("a/b"), error_code::unsupported_platform);
    expect_error(resolve_path("."), error_code::unsupported_platform);

    // Test 2: a bad path is still reported as one
    expect_error(resolve_path("../save.json"), error_code::invalid_argument);
}
#endif
