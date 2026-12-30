#include <datacoe/utils/fail_point.hpp>
#include <datacoe/utils/io.hpp>
#include <datacoe/utils/paths.hpp>
#include <datacoe_config.hpp>
#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <system_error>

#if DATACOE_LOGGING
    #include <logcoe.hpp>
#endif

// logcoe has ERROR and DEBUG enumerators that don't compile after the Windows headers,
// so datacoe_config.hpp and logcoe stay above this block
#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef _WIN32_WINNT
        #define _WIN32_WINNT 0x0601
    #endif
    #include <shlobj.h>
#elif defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
    #include <pwd.h>
    #include <unistd.h>
    #include <cerrno>
    #include <cstddef>
    #include <cstdlib>
    #include <vector>
    #ifdef __APPLE__
        #include <mach-o/dyld.h>
        #include <cstdint>
    #endif
#endif

namespace datacoe
{
    namespace
    {
        constexpr std::size_t MAX_GAME_NAME_LENGTH = 64;

        [[nodiscard]] bool is_allowed_character(char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   std::string_view(" ._-'").contains(c);
        }

        [[nodiscard]] bool is_reserved_name(std::string_view game_name)
        {
            std::string stem(game_name.substr(0, game_name.find('.')));
            while (stem.ends_with(' '))
                stem.pop_back();

            for (char &c : stem)
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');

            if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") return true;

            return stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && stem[3] >= '0' &&
                   stem[3] <= '9';
        }

        [[nodiscard]] std::expected<void, error> check_game_name(std::string_view game_name, std::string_view method)
        {
            std::string reason;
            if (game_name.empty())
                reason = "it is empty";
            else if (game_name.size() > MAX_GAME_NAME_LENGTH)
                reason = std::format("it is longer than {} characters", MAX_GAME_NAME_LENGTH);
            else if (!std::ranges::all_of(game_name, is_allowed_character))
                reason = "only ASCII letters, digits, space and . _ - ' are allowed";
            else if (game_name.front() == '.' || game_name.front() == ' ' || game_name.back() == '.' ||
                     game_name.back() == ' ')
                reason = "it can't start or end with a dot or a space";
            else if (is_reserved_name(game_name))
                reason = "it is a reserved name on Windows";
            else
                return {};

            return std::unexpected(internal::make_error(
                error_code::invalid_argument, std::format("{}: bad game name '{}', {}", method, game_name, reason)));
        }

#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
        void warn_if_relative(const std::filesystem::path &value, std::string_view variable, std::string_view method)
        {
            if (!value.empty())
                logcoe::warning(std::format("{}: {} is not an absolute path, ignoring it: {}", method, variable,
                                            internal::path_text(value)));
        }
#endif

#if defined(_WIN32)
        [[nodiscard]] std::filesystem::path env_path(const wchar_t *name)
        {
            const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
            if (size == 0) return {};

            std::wstring value(size, L'\0');
            const DWORD length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
            if (length >= size) return {};

            value.resize(length);
            return value;
        }

        [[nodiscard]] std::filesystem::path roaming_app_data()
        {
            PWSTR folder = nullptr;
            const HRESULT result = SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &folder);

            std::filesystem::path path;
            if (SUCCEEDED(result)) path = folder;

            CoTaskMemFree(folder);
            return path;
        }
#elif defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
        [[nodiscard]] std::filesystem::path env_path(const char *name)
        {
            const char *value = std::getenv(name);
            return value ? std::filesystem::path(value) : std::filesystem::path();
        }

        [[nodiscard]] std::filesystem::path passwd_home()
        {
            const long suggested = sysconf(_SC_GETPW_R_SIZE_MAX);
            std::vector<char> buffer(suggested > 0 ? static_cast<std::size_t>(suggested) : 1024);

            passwd entry{};
            passwd *result = nullptr;
            int status = 0;
            while ((status = getpwuid_r(getuid(), &entry, buffer.data(), buffer.size(), &result)) == ERANGE)
                buffer.resize(buffer.size() * 2);

            if (internal::should_fail(internal::fail_point::home_lookup)) status = EIO;
            if (status != 0 || !result || !result->pw_dir) return {};

            return result->pw_dir;
        }
#endif

        [[nodiscard]] std::expected<std::filesystem::path, error> find_data_directory(
            [[maybe_unused]] std::string_view method)
        {
#if defined(_WIN32)
            const auto app_data = env_path(L"APPDATA");
            if (app_data.is_absolute()) return app_data;

            warn_if_relative(app_data, "APPDATA", method);
            const auto folder = roaming_app_data();
            if (!folder.is_absolute())
                return std::unexpected(
                    internal::make_error(error_code::path_resolution_failure,
                                         std::format("{}: could not find the roaming AppData folder", method)));

            return folder;
#elif defined(__APPLE__)
            auto home = env_path("HOME");
            if (!home.is_absolute())
            {
                warn_if_relative(home, "HOME", method);
                home = passwd_home();
            }

            if (!home.is_absolute())
                return std::unexpected(internal::make_error(error_code::path_resolution_failure,
                                                            std::format("{}: could not find the home folder", method)));

            return home / "Library/Application Support";
#elif defined(__linux__) && !defined(__ANDROID__)
            const auto data_home = env_path("XDG_DATA_HOME");
            if (data_home.is_absolute()) return data_home;

            warn_if_relative(data_home, "XDG_DATA_HOME", method);
            auto home = env_path("HOME");
            if (!home.is_absolute())
            {
                warn_if_relative(home, "HOME", method);
                home = passwd_home();
            }

            if (!home.is_absolute())
                return std::unexpected(internal::make_error(error_code::path_resolution_failure,
                                                            std::format("{}: could not find the home folder", method)));

            return home / ".local/share";
#elif defined(__EMSCRIPTEN__)
            return "/datacoe";
#else
            return std::unexpected(internal::make_error(error_code::unsupported_platform,
                                                        std::format("{}: this platform is not supported", method)));
#endif
        }

        [[nodiscard]] std::expected<std::filesystem::path, error> find_executable_directory(std::string_view method)
        {
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
    #if defined(_WIN32)
            std::wstring buffer(MAX_PATH, L'\0');
            DWORD length = 0;
            while ((length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()))) ==
                   buffer.size())
                buffer.resize(buffer.size() * 2);

            if (length == 0 || internal::should_fail(internal::fail_point::executable_path))
                return std::unexpected(internal::make_error(
                    error_code::path_resolution_failure,
                    std::format("{}: could not find the executable, error {}", method, GetLastError())));

            buffer.resize(length);
            const std::filesystem::path executable(buffer);
    #else
        #ifdef __APPLE__
            std::uint32_t size = 0;
            _NSGetExecutablePath(nullptr, &size);
            std::string buffer(size, '\0');
            if (_NSGetExecutablePath(buffer.data(), &size) != 0)
                return std::unexpected(internal::make_error(error_code::path_resolution_failure,
                                                            std::format("{}: could not find the executable", method)));

            const char *executable_link = buffer.c_str();
        #else
            const char *executable_link = "/proc/self/exe";
        #endif
            std::error_code ec;
            const auto executable = std::filesystem::canonical(executable_link, ec);
            if (internal::should_fail(internal::fail_point::executable_path))
                ec = std::make_error_code(std::errc::io_error);
            if (ec)
                return std::unexpected(
                    internal::make_error(error_code::path_resolution_failure,
                                         std::format("{}: could not find the executable: {}", method, ec.message())));
    #endif
            auto directory = executable.parent_path();
            logcoe::debug(std::format("{}: executable directory is {}", method, internal::path_text(directory)));
            return directory;
#else
            return std::unexpected(internal::make_error(error_code::unsupported_platform,
                                                        std::format("{}: this platform is not supported", method)));
#endif
        }
    } // namespace

    std::expected<std::filesystem::path, error> user_data_directory(std::string_view game_name)
    {
        constexpr std::string_view NAME = "datacoe::user_data_directory()";

        const auto valid = check_game_name(game_name, NAME);
        if (!valid) return std::unexpected(valid.error());

        const auto base = find_data_directory(NAME);
        if (!base) return std::unexpected(base.error());

        auto directory = *base / game_name;
        logcoe::debug(std::format("{}: user data directory is {}", NAME, internal::path_text(directory)));
        return directory;
    }

    std::expected<std::filesystem::path, error> executable_directory()
    {
        return find_executable_directory("datacoe::executable_directory()");
    }

    std::expected<std::filesystem::path, error> resolve_path(const std::filesystem::path &relative)
    {
        constexpr std::string_view NAME = "datacoe::resolve_path()";

        const auto normalized = relative.lexically_normal();
        if (relative.empty() || relative.has_root_name() || relative.has_root_directory() ||
            *normalized.begin() == "..")
            return std::unexpected(internal::make_error(
                error_code::invalid_argument,
                std::format("{}: path has to be relative and stay inside the executable folder: '{}'", NAME,
                            internal::path_text(relative))));

        auto directory = find_executable_directory(NAME);
        if (!directory || normalized == ".") return directory;

        return *directory / normalized;
    }
} // namespace datacoe
