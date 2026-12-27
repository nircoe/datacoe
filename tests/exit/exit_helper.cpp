#include <datacoe/save_load.hpp>
#include <datacoe/saveable.hpp>
#include <datacoe/utils/error.hpp>
#include <datacoe/utils/work_queue.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <functional>
#include <future>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
    constexpr std::size_t LARGE_SIZE = 4 * 1024 * 1024;
    constexpr auto WATCHDOG_TIMEOUT = std::chrono::seconds(60);

    struct plain_save
    {
        std::string nickname;
        int highscore = 0;

        bool operator==(const plain_save &) const = default;
    };
    DATACOE_SAVEABLE(plain_save, nickname, highscore)

    enum class game_mode
    {
        story,
        arcade
    };
    NLOHMANN_JSON_SERIALIZE_ENUM(game_mode, {{game_mode::story, "story"}, {game_mode::arcade, "arcade"}})

    struct mode_save
    {
        game_mode mode = game_mode::story;

        bool operator==(const mode_save &) const = default;
    };
    DATACOE_SAVEABLE(mode_save, mode)

    plain_save large_save()
    {
        return plain_save{std::string(LARGE_SIZE, 'x'), 0};
    }

    template <typename T>
    bool is_ready(const std::shared_future<T> &future)
    {
        return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }

    class future_checker
    {
        std::vector<std::function<bool()>> m_checks;

    public:
        future_checker() = default;

        future_checker(const future_checker &) = delete;
        future_checker &operator=(const future_checker &) = delete;

        ~future_checker()
        {
            if (!std::ranges::all_of(m_checks, [](const auto &check) { return check(); })) std::_Exit(1);
        }

        void add_save(std::future<std::expected<void, datacoe::error>> future)
        {
            m_checks.emplace_back([saving = future.share()]() { return is_ready(saving) && saving.get().has_value(); });
        }

        template <typename T>
        void add_load(std::future<std::expected<T, datacoe::error>> future, T expected)
        {
            m_checks.emplace_back(
                [loading = future.share(), expected = std::move(expected)]()
                { return is_ready(loading) && loading.get().has_value() && *loading.get() == expected; });
        }
    };

    void queue_save_and_load(future_checker &checker, const std::filesystem::path &dir)
    {
        const plain_save small{"nir", 42};

        checker.add_save(datacoe::save_async(dir / "large.json", large_save()));
        checker.add_save(datacoe::save_async(dir / "small.json", small));
        checker.add_load(datacoe::load_async<plain_save>(dir / "small.json"), small);
    }

    class save_on_destroy
    {
        std::filesystem::path m_dir;
        future_checker &m_checker;

    public:
        save_on_destroy(std::filesystem::path dir, future_checker &checker) : m_dir(std::move(dir)), m_checker(checker)
        {
        }

        save_on_destroy(const save_on_destroy &) = delete;
        save_on_destroy &operator=(const save_on_destroy &) = delete;

        ~save_on_destroy()
        {
            if (!datacoe::save(m_dir / "blocking.json", plain_save{"blocking", 1})) std::_Exit(1);
            m_checker.add_save(datacoe::save_async(m_dir / "async.json", large_save()));
        }
    };

    class queue_on_destroy
    {
        std::filesystem::path m_dir;
        future_checker &m_checker;

    public:
        queue_on_destroy(std::filesystem::path dir, future_checker &checker) : m_dir(std::move(dir)), m_checker(checker)
        {
        }

        queue_on_destroy(const queue_on_destroy &) = delete;
        queue_on_destroy &operator=(const queue_on_destroy &) = delete;

        ~queue_on_destroy() { queue_save_and_load(m_checker, m_dir); }
    };
} // namespace

int main(int argc, char **argv)
{
    std::jthread(
        []()
        {
            std::this_thread::sleep_for(WATCHDOG_TIMEOUT);
            std::_Exit(2);
        })
        .detach();

    if (argc != 3) return 1;
    const std::string_view mode = argv[1];
    const std::filesystem::path dir = argv[2];

    // Made before the first async call, so it's destroyed after the exit handler of datacoe has run
    static future_checker s_checker;

    if (mode == "enum_wait")
    {
        const mode_save arcade{game_mode::arcade};

        // The enum's static table is built by this first save, before main returns, so only the wait keeps it alive
        s_checker.add_save(datacoe::save_async(dir / "mode.json", arcade));
        s_checker.add_save(datacoe::save_async(dir / "large.json", large_save()));
        s_checker.add_load(datacoe::load_async<mode_save>(dir / "mode.json"), arcade);
        datacoe::wait_for_pending();
        return 0;
    }
    if (mode == "return")
    {
        queue_save_and_load(s_checker, dir);
        return 0;
    }
    if (mode == "std_exit")
    {
        queue_save_and_load(s_checker, dir);
        std::exit(0);
    }
    if (mode == "static_destructor")
    {
        static save_on_destroy s_saver(dir, s_checker);
        s_checker.add_save(datacoe::save_async(dir / "large.json", large_save()));
        return 0;
    }
    if (mode == "first_call_in_static_destructor")
    {
        static queue_on_destroy s_queuer(dir, s_checker);
        return 0;
    }
    return 1;
}
