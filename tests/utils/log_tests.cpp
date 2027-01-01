#include <datacoe/utils/log.hpp>
#include <datacoe_config.hpp>
#include <support/test_support.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <string>

#if DATACOE_LOGGING

using namespace datacoe;
using namespace test_utils;

namespace
{
    [[nodiscard]] std::string log_every_level()
    {
        const cout_capture capture;
        internal::log_debug("debug line");
        internal::log_info("info line");
        internal::log_warning("warning line");
        internal::log_error("error line");
        return capture.text();
    }

    bool contains(const std::string &text, const std::string &part)
    {
        return text.find(part) != std::string::npos;
    }
} // namespace

//==============================================================================
//                                 Log Tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(LogTests, "Log tag and level tests");

class LogTests : public ::testing::Test
{
protected:
    void TearDown() override { set_log_level(log_level::warning); }
};

//==============================================================================
//                               Default Level
//==============================================================================

// Keep this first. The other tests set the level back to warning, which would hide a wrong default
TEST_F(LogTests, DefaultLevel)
{
    const auto text = log_every_level();

    // Test 1: warnings and errors show under the datacoe tag
    {
        EXPECT_TRUE(contains(text, "[datacoe]")) << text;
        EXPECT_TRUE(contains(text, "warning line")) << text;
        EXPECT_TRUE(contains(text, "error line")) << text;
    }

    // Test 2: info and debug are hidden
    {
        EXPECT_FALSE(contains(text, "info line")) << text;
        EXPECT_FALSE(contains(text, "debug line")) << text;
    }
}

//==============================================================================
//                               Set Log Level
//==============================================================================

TEST_F(LogTests, SetLogLevel)
{
    // Test 1: info shows info lines but not debug lines
    {
        set_log_level(log_level::info);
        const auto text = log_every_level();

        EXPECT_TRUE(contains(text, "info line")) << text;
        EXPECT_FALSE(contains(text, "debug line")) << text;
    }

    // Test 2: debug shows debug lines
    {
        set_log_level(log_level::debug);
        const auto text = log_every_level();

        EXPECT_TRUE(contains(text, "debug line")) << text;
    }

    // Test 3: error hides warnings
    {
        set_log_level(log_level::error);
        const auto text = log_every_level();

        EXPECT_FALSE(contains(text, "warning line")) << text;
        EXPECT_TRUE(contains(text, "error line")) << text;
    }

    // Test 4: none hides errors
    {
        set_log_level(log_level::none);

        EXPECT_EQ(log_every_level(), "");
    }
}

#endif
