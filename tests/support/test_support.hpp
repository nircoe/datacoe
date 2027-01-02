#pragma once

#include <datacoe/encryption_key.hpp>
#include <datacoe/saveable.hpp>
#include <datacoe/utils/error.hpp>
#include <datacoe/utils/fail_point.hpp>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <csignal>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
    #include <process.h>
#else
    #include <sys/resource.h>
    #include <unistd.h>
#endif

namespace test_utils
{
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

    class cout_capture
    {
        std::ostringstream m_output;
        std::streambuf *m_old = std::cout.rdbuf(m_output.rdbuf());

    public:
        cout_capture() = default;

        cout_capture(const cout_capture &) = delete;
        cout_capture &operator=(const cout_capture &) = delete;

        ~cout_capture() { std::cout.rdbuf(m_old); }

        std::string text() const { return m_output.str(); }
    };

    struct player_save
    {
        std::string nickname;
        int highscore = 0;
        std::vector<int> unlocked;

        bool operator==(const player_save &) const = default;
    };
    DATACOE_SAVEABLE(player_save, nickname, highscore, unlocked)

    struct measurement_save
    {
        double value = 0.0;

        bool operator==(const measurement_save &) const = default;
    };
    DATACOE_SAVEABLE(measurement_save, value)

    struct nlohmann_macro_save
    {
        int value = 0;
    };
    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(nlohmann_macro_save, value)

    struct throwing_save
    {
        int value = 0;
    };

    inline void to_json(nlohmann::json &, const throwing_save &)
    {
        throw std::runtime_error("throwing_save to_json");
    }

    inline void from_json(const nlohmann::json &, throwing_save &)
    {
        throw std::runtime_error("throwing_save from_json");
    }

    // A constructor that always throws fails the MSVC build with unreachable code (C4702) inside nlohmann
    inline bool g_throw_in_ctor = false;

    struct throwing_ctor_save
    {
        throwing_ctor_save()
        {
            if (g_throw_in_ctor) throw std::runtime_error("throwing_ctor_save constructor");
        }
    };

    inline void to_json(nlohmann::json &, const throwing_ctor_save &) { }

    inline void from_json(const nlohmann::json &, throwing_ctor_save &) { }

    // No to_json/from_json on purpose, for the negative concept checks
    struct plain_struct
    {
        int a = 0;
    };

    // Has to_json/from_json, so the only thing missing for saveable is the default constructor
    struct no_default_save
    {
        explicit no_default_save(int);
    };

    inline void to_json(nlohmann::json &, const no_default_save &) { }

    inline void from_json(const nlohmann::json &, no_default_save &) { }

    inline int process_id()
    {
#ifdef _WIN32
        return _getpid();
#else
        return getpid();
#endif
    }

    // Unique directory per process, suite and test, removed again when it goes out of scope
    class temp_dir
    {
        std::filesystem::path m_path;

    public:
        temp_dir()
        {
            const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
#ifdef __EMSCRIPTEN__
            const std::filesystem::path root = "/datacoe";
#else
            const auto root = std::filesystem::temp_directory_path();
#endif
            m_path = root / std::format("datacoe_tests_{}_{}_{}", process_id(), info->test_suite_name(), info->name());

            std::error_code ec;
            std::filesystem::remove_all(m_path, ec);
            std::filesystem::create_directories(m_path, ec);
        }

        temp_dir(const temp_dir &) = delete;
        temp_dir &operator=(const temp_dir &) = delete;

        ~temp_dir()
        {
            std::error_code ec;
            std::filesystem::remove_all(m_path, ec);
        }

        const std::filesystem::path &path() const noexcept { return m_path; }

        std::filesystem::path operator/(const std::string &name) const { return m_path / name; }
    };

    // Sets the permissions of a path and gives the owner full access back on scope exit,
    // so temp_dir can still remove it. Declare it in the test body, not in the fixture
    class permission_guard
    {
        std::filesystem::path m_path;
        std::error_code m_ec;

    public:
        permission_guard(std::filesystem::path path, std::filesystem::perms restricted) : m_path(std::move(path))
        {
            std::filesystem::permissions(m_path, restricted, m_ec);
        }

        permission_guard(const permission_guard &) = delete;
        permission_guard &operator=(const permission_guard &) = delete;

        ~permission_guard()
        {
            std::error_code ec;
            std::filesystem::permissions(m_path, std::filesystem::perms::owner_all, ec);
        }

        const std::error_code &error() const noexcept { return m_ec; }
    };

    // Turns a fail point on for the scope. Declare it in the test body, not in the fixture
    class fail_point_guard
    {
        datacoe::internal::fail_point m_point;

    public:
        explicit fail_point_guard(datacoe::internal::fail_point point) : m_point(point)
        {
            datacoe::internal::set_fail_point(m_point, true);
        }

        fail_point_guard(const fail_point_guard &) = delete;
        fail_point_guard &operator=(const fail_point_guard &) = delete;

        ~fail_point_guard() { datacoe::internal::set_fail_point(m_point, false); }
    };

#ifndef _WIN32
    // Caps the size of files this process can write and ignores SIGXFSZ, so a write past the cap fails
    // instead of killing the process. Both are restored on scope exit. Declare it in the test body
    class file_size_limit_guard
    {
        rlimit m_old{};
        void (*m_old_handler)(int) = SIG_ERR;
        bool m_active = false;

    public:
        explicit file_size_limit_guard(rlim_t limit)
        {
            if (getrlimit(RLIMIT_FSIZE, &m_old) != 0) return;

            m_old_handler = std::signal(SIGXFSZ, SIG_IGN);
            rlimit lowered = m_old;
            lowered.rlim_cur = limit;
            if (setrlimit(RLIMIT_FSIZE, &lowered) != 0)
            {
                std::signal(SIGXFSZ, m_old_handler);
                return;
            }
            m_active = true;
        }

        file_size_limit_guard(const file_size_limit_guard &) = delete;
        file_size_limit_guard &operator=(const file_size_limit_guard &) = delete;

        ~file_size_limit_guard()
        {
            if (!m_active) return;
            setrlimit(RLIMIT_FSIZE, &m_old);
            std::signal(SIGXFSZ, m_old_handler);
        }

        bool active() const noexcept { return m_active; }
    };
#endif

    template <typename T>
    void expect_error(const std::expected<T, datacoe::error> &result, datacoe::error_code code)
    {
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().code, code);
    }

    // Temp files a save of target_path leaves behind, named <filename>.<token>.datacoe.tmp
    inline std::vector<std::filesystem::path> temp_files(const std::filesystem::path &target_path)
    {
        std::vector<std::filesystem::path> found;
        const auto prefix = target_path.filename().string() + ".";
        const std::string suffix = ".datacoe.tmp";

        std::error_code ec;
        for (const auto &entry : std::filesystem::directory_iterator(target_path.parent_path(), ec))
        {
            const auto name = entry.path().filename().string();
            if (name.size() > prefix.size() + suffix.size() && name.starts_with(prefix) && name.ends_with(suffix))
                found.push_back(entry.path());
        }
        return found;
    }

    inline std::string read_text(const std::filesystem::path &path)
    {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    inline void write_text(const std::filesystem::path &path, const std::string &text)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
    }

    inline constexpr datacoe::encryption_key TEST_KEY = {
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10,
        0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20,
    };

    inline constexpr datacoe::encryption_key OTHER_KEY = {
        0x20, 0x1F, 0x1E, 0x1D, 0x1C, 0x1B, 0x1A, 0x19, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11,
        0x10, 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,
    };

    inline const std::string ENCRYPTED_PREFIX = "DATACOE";

    // Real encrypted save from the first datacoe format, it has to be rejected
    inline const std::string GOLDEN_ENCRYPTED_SAVE =
        "DATACOE_ENCRYPTED"
        "V8sE3TRe59sbOtQANeoLtYM6QEvk9PS0XKGBlXJ7zNTd3sadxou/aF6hgyr2auTOMkp8a5mT\n"
        "ctT8c1rX0d4fDw==\n";

    inline const std::string GOLDEN_PLAIN_JSON = R"({"highscore":7,"nickname":"golden"})";
} // namespace test_utils
