#include <datacoe/save_load.hpp>
#include <datacoe/utils/error.hpp>
#include <datacoe/utils/log.hpp>
#include <datacoe/utils/paths.hpp>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <string>
#include <utility>

namespace
{
    struct counter_save
    {
        int value = 0;
    };
    DATACOE_SAVEABLE(counter_save, value)

    std::string error_name(datacoe::error_code code)
    {
        if (code == datacoe::error_code::file_not_found) return "file_not_found";
        if (code == datacoe::error_code::file_read_failure) return "file_read_failure";
        if (code == datacoe::error_code::file_write_failure) return "file_write_failure";
        if (code == datacoe::error_code::invalid_argument) return "invalid_argument";
        return "error " + std::to_string(std::to_underlying(code));
    }

    int count_visits(const std::filesystem::path &path)
    {
        const auto loaded = datacoe::load<counter_save>(path);
        if (!loaded && loaded.error().code != datacoe::error_code::file_not_found)
        {
            std::cout << loaded.error().message << std::endl;
            return 1;
        }

        const counter_save counter{loaded ? loaded->value + 1 : 1};
        const auto saved = datacoe::save(path, counter);
        if (!saved)
        {
            std::cout << saved.error().message << std::endl;
            return 1;
        }

        std::cout << "counter: " << counter.value << std::endl;
        return 0;
    }

    // Steps are save:<name>:<number>, load:<name> and delete:<name>
    void run_step(const std::filesystem::path &directory, const std::string &step)
    {
        const std::size_t first = step.find(':');
        const std::size_t second = step.find(':', first + 1);
        const auto action = step.substr(0, first);
        const auto name = step.substr(first + 1, second - first - 1);

        std::string result;
        if (action == "load")
        {
            const auto loaded = datacoe::load<counter_save>(directory / name);
            result = loaded ? std::to_string(loaded->value) : error_name(loaded.error().code);
        }
        else
        {
            const auto done = action == "save"
                                  ? datacoe::save(directory / name, counter_save{std::stoi(step.substr(second + 1))})
                                  : datacoe::delete_save(directory / name);
            result = done ? "ok" : error_name(done.error().code);
        }
        std::cout << step << " -> " << result << std::endl;
    }
} // namespace

int main(int argc, char **argv)
{
    datacoe::set_log_level(datacoe::log_level::none);

    const auto directory = datacoe::user_data_directory("web_page");
    if (!directory)
    {
        std::cout << directory.error().message << std::endl;
        return 1;
    }

    if (argc < 2) return count_visits(*directory / "counter.json");

    for (int i = 1; i < argc; ++i)
        run_step(*directory, argv[i]);
    return 0;
}
