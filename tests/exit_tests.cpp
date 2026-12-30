#include <support/test_support.hpp>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <testcoe.hpp>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <string>

using namespace test_utils;

namespace
{
    constexpr std::size_t LARGE_SIZE = 4 * 1024 * 1024;

    int run_helper(const std::string &mode, const std::filesystem::path &dir)
    {
        const auto helper = std::filesystem::path(DATACOE_TEST_EXE_DIR) / "datacoe_exit_helper";
        auto command = std::format("\"{}\" {} \"{}\"", helper.string(), mode, dir.string());
#ifdef _WIN32
        // cmd.exe drops the first and last quote of the command
        command = std::format("\"{}\"", command);
#endif
        return std::system(command.c_str());
    }

    void expect_json(const std::filesystem::path &path, const nlohmann::json &expected)
    {
        // EXPECT_EQ would print megabytes on a failure
        EXPECT_TRUE(nlohmann::json::parse(read_text(path), nullptr, false) == expected) << path;
    }

    void expect_large(const std::filesystem::path &path)
    {
        expect_json(path, {{"nickname", std::string(LARGE_SIZE, 'x')}, {"highscore", 0}});
    }
} // namespace

//==============================================================================
//                  ExitTests - queued work when the program ends
//==============================================================================

TESTCOE_DESCRIBE_SUITE(ExitTests, "Queued work at program exit tests");

class ExitTests : public ::testing::Test
{
protected:
    temp_dir m_dir;
};

//==============================================================================
//                              Wait Before Return
//==============================================================================

TEST_F(ExitTests, SerializedEnumWithWait)
{
    ASSERT_EQ(run_helper("enum_wait", m_dir.path()), 0);

    expect_large(m_dir / "large.json");
    expect_json(m_dir / "mode.json", {{"mode", "arcade"}});
}

//==============================================================================
//                                  No Wait
//==============================================================================

TEST_F(ExitTests, ReturnFromMain)
{
    ASSERT_EQ(run_helper("return", m_dir.path()), 0);

    expect_large(m_dir / "large.json");
    expect_json(m_dir / "small.json", {{"nickname", "nir"}, {"highscore", 42}});
}

TEST_F(ExitTests, StdExit)
{
    ASSERT_EQ(run_helper("std_exit", m_dir.path()), 0);

    expect_large(m_dir / "large.json");
    expect_json(m_dir / "small.json", {{"nickname", "nir"}, {"highscore", 42}});
}

//==============================================================================
//                             Static Destructors
//==============================================================================

TEST_F(ExitTests, SaveInStaticDestructor)
{
    ASSERT_EQ(run_helper("static_destructor", m_dir.path()), 0);

    expect_large(m_dir / "large.json");
    expect_json(m_dir / "blocking.json", {{"nickname", "blocking"}, {"highscore", 1}});
    expect_large(m_dir / "async.json");
}

TEST_F(ExitTests, FirstAsyncCallInStaticDestructor)
{
    ASSERT_EQ(run_helper("first_call_in_static_destructor", m_dir.path()), 0);

    expect_large(m_dir / "large.json");
    expect_json(m_dir / "small.json", {{"nickname", "nir"}, {"highscore", 42}});
}
