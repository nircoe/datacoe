#include <datacoe/save_load.hpp>
#include <datacoe/utils/crypto.hpp>
#include <datacoe/utils/work_queue.hpp>
#include <datacoe_config.hpp>
#include <support/test_support.hpp>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <testcoe.hpp>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <future>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

using namespace datacoe;
using namespace test_utils;

namespace
{
    template <typename Key>
    concept can_save_with =
        requires(const std::filesystem::path &path, const player_save &data, const Key &key) { save(path, data, key); };

    // A bool must not turn into a key
    static_assert(can_save_with<encryption_key>);
    static_assert(!can_save_with<bool>);

    struct json_save
    {
        nlohmann::json value;
    };

    void to_json(nlohmann::json &j, const json_save &data)
    {
        j = data.value;
    }

    void from_json(const nlohmann::json &j, json_save &data)
    {
        data.value = j;
    }

    std::string nested_text(std::size_t depth)
    {
        return std::string(depth, '[') + std::string(depth, ']');
    }

    void expect_round_trip(const std::filesystem::path &path, const player_save &data, bool encrypt = false)
    {
        const auto saved = encrypt ? save(path, data, TEST_KEY) : save(path, data);
        ASSERT_TRUE(saved.has_value()) << saved.error().message;

        const auto loaded = encrypt ? load<player_save>(path, TEST_KEY) : load<player_save>(path);
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(*loaded, data);
    }

    void expect_loads(const std::filesystem::path &path, const player_save &expected, bool encrypt = false)
    {
        const auto loaded = encrypt ? load<player_save>(path, TEST_KEY) : load<player_save>(path);
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(*loaded, expected);
    }

    void expect_nesting_limit(const std::filesystem::path &path, bool encrypt)
    {
        const auto save_text = [&](const std::string &text)
        {
            const json_save data{nlohmann::json::parse(text)};
            return encrypt ? save(path, data, TEST_KEY) : save(path, data);
        };
        const auto load_text = [&] { return encrypt ? load<json_save>(path, TEST_KEY) : load<json_save>(path); };
        const auto write_raw = [&](const std::string &text)
        {
            if (!encrypt) return write_text(path, text);

            const auto encrypted = internal::encrypt(text, TEST_KEY, "test");
            ASSERT_TRUE(encrypted.has_value()) << encrypted.error().message;
            write_text(path, *encrypted);
        };
        const auto expect_loads_limit = [&]
        {
            const auto loaded = load_text();
            ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
            EXPECT_EQ(loaded->value.dump(), nested_text(100));
        };

        const auto saved = save_text(nested_text(100));
        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        expect_loads_limit();

        const auto too_deep = save_text(nested_text(101));
        ASSERT_NO_FATAL_FAILURE(expect_error(too_deep, error_code::serialization_failure));
        EXPECT_EQ(too_deep.error().message, "datacoe::save(): the data is nested deeper than 100 levels");
        expect_loads_limit();
        EXPECT_TRUE(temp_files(path).empty());

        write_raw(nested_text(100));
        expect_loads_limit();

        write_raw(nested_text(101));
        const auto loaded = load_text();
        ASSERT_NO_FATAL_FAILURE(expect_error(loaded, error_code::parse_failure));
        EXPECT_EQ(loaded.error().message, "datacoe::load(): the data is nested deeper than 100 levels");
    }

#ifndef __EMSCRIPTEN__
    // Blocks the work queue until the returned promise gets a value or is destroyed
    [[nodiscard]] std::promise<void> hold_work_queue()
    {
        std::promise<void> release;
        internal::queue_work([released = release.get_future().share()]() { released.wait(); });
        return release;
    }
#endif

    template <typename T>
    bool is_ready(const std::future<T> &future)
    {
        return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }

#ifndef __EMSCRIPTEN__
    constexpr int WRITER_COUNT = 4;
    constexpr int READER_COUNT = 4;
    constexpr int SAVES_PER_WRITER = 50;
#endif
    constexpr int SEQUENCE_SPAN = 1000;
    constexpr std::size_t PAYLOAD_SIZE = 3000;

    player_save make_payload(int writer, int sequence)
    {
        const int value = writer * SEQUENCE_SPAN + sequence;
        return player_save{std::format("writer_{}_{}", writer, sequence), value, std::vector<int>(PAYLOAD_SIZE, value)};
    }

#ifndef __EMSCRIPTEN__
    bool is_consistent(const player_save &data)
    {
        return data == make_payload(data.highscore / SEQUENCE_SPAN, data.highscore % SEQUENCE_SPAN);
    }

    struct thread_result
    {
        int ok_count = 0;
        std::string first_problem;
    };

    void run_concurrent_save_and_load(const temp_dir &dir, const std::string &file_name, bool encrypt)
    {
        const auto path = dir / file_name;
        const auto save_payload = [&](const player_save &data)
        { return encrypt ? save(path, data, TEST_KEY) : save(path, data); };
        const auto load_payload = [&] { return encrypt ? load<player_save>(path, TEST_KEY) : load<player_save>(path); };

        const auto baseline = save_payload(make_payload(0, 0));
        ASSERT_TRUE(baseline.has_value()) << baseline.error().message;

        std::atomic<bool> go = false;
        std::atomic<int> writers_done = 0;
        std::vector<thread_result> writer_results(WRITER_COUNT);
        std::vector<thread_result> reader_results(READER_COUNT);
        std::vector<std::jthread> threads;

        for (int w = 0; w < WRITER_COUNT; ++w)
        {
            threads.emplace_back(
                [&, w]
                {
                    while (!go)
                        std::this_thread::yield();
                    auto &result = writer_results[static_cast<std::size_t>(w)];
                    for (int i = 0; i < SAVES_PER_WRITER; ++i)
                    {
                        const auto saved = save_payload(make_payload(w, i));
                        if (saved)
                            ++result.ok_count;
                        else if (result.first_problem.empty())
                            result.first_problem = saved.error().message;
                    }
                    ++writers_done;
                });
        }

        for (int r = 0; r < READER_COUNT; ++r)
        {
            threads.emplace_back(
                [&, r]
                {
                    while (!go)
                        std::this_thread::yield();
                    auto &result = reader_results[static_cast<std::size_t>(r)];
                    // Loads at least once, even if the writers finish before this thread gets scheduled.
                    do
                    {
                        const auto loaded = load_payload();
                        if (loaded && is_consistent(*loaded))
                            ++result.ok_count;
                        else if (result.first_problem.empty())
                            result.first_problem =
                                loaded ? "torn payload: " + loaded->nickname : loaded.error().message;
                    } while (writers_done < WRITER_COUNT);
                });
        }

        go = true;
        for (auto &thread : threads)
            thread.join();

        for (const auto &result : writer_results)
        {
            EXPECT_EQ(result.ok_count, SAVES_PER_WRITER) << result.first_problem;
            EXPECT_TRUE(result.first_problem.empty()) << result.first_problem;
        }
        for (const auto &result : reader_results)
        {
            EXPECT_GT(result.ok_count, 0);
            EXPECT_TRUE(result.first_problem.empty()) << result.first_problem;
        }

        EXPECT_TRUE(temp_files(path).empty());
        EXPECT_EQ(std::distance(std::filesystem::directory_iterator(dir.path()), std::filesystem::directory_iterator()),
                  1);

        const auto final_load = load_payload();
        ASSERT_TRUE(final_load.has_value()) << final_load.error().message;
        EXPECT_TRUE(is_consistent(*final_load));
        EXPECT_LT(final_load->highscore / SEQUENCE_SPAN, WRITER_COUNT);
        EXPECT_LT(final_load->highscore % SEQUENCE_SPAN, SAVES_PER_WRITER);
    }
#endif
} // namespace

//==============================================================================
//                    SaveLoadTests - save and load API tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(SaveLoadTests, "Save and load API tests");

class SaveLoadTests : public ::testing::Test
{
protected:
    temp_dir m_dir;

    // Queued work must not outlive its test
    void TearDown() override { wait_for_pending(); }
};

//==============================================================================
//                              Plain Round Trip
//==============================================================================

TEST_F(SaveLoadTests, PlainRoundTrip)
{
    // Test 1: save then load, then overwrite with new data
    {
        const auto path = m_dir / "save.json";

        expect_round_trip(path, player_save{"nir", 42, {}});
        expect_round_trip(path, player_save{"second", 7, {}});
    }

    // Test 2: special characters and unicode in the nickname
    expect_round_trip(m_dir / "special.json",
                      player_save{"Zo\xc3\xab \"quoted\" \\ back\nline\ttab \xe2\x82\xac", 1, {}});
    expect_round_trip(m_dir / "emoji.json", player_save{"\xf0\x9f\x8e\xae player", 1, {}});

    // Test 3: empty nickname
    expect_round_trip(m_dir / "empty.json", player_save{"", 5, {}});

    // Test 4: biggest highscore
    expect_round_trip(m_dir / "max.json", player_save{"max", INT_MAX, {}});

    // Test 5: 100 KB nickname
    expect_round_trip(m_dir / "big.json", player_save{std::string(100 * 1024, 'x'), 1, {}});

    // Test 6: populated vector
    expect_round_trip(m_dir / "unlocked.json", player_save{"collector", 3, {1, 2, 3, 5, 8, 13}});

    // Test 7: the file on disk is readable JSON and no temp file is left
    {
        const auto path = m_dir / "readable.json";
        const auto saved = save(path, player_save{"readable", 9, {}});
        ASSERT_TRUE(saved.has_value()) << saved.error().message;

        const auto text = read_text(path);
        EXPECT_NE(text.find("\"nickname\""), std::string::npos);
        EXPECT_TRUE(nlohmann::json::accept(text));
        EXPECT_TRUE(temp_files(path).empty());
    }
}

//==============================================================================
//                                  Encryption
//==============================================================================

TEST_F(SaveLoadTests, EncryptedRoundTrip)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    // Test 1: file is encrypted on disk and loads with the same key
    {
        const auto path = m_dir / "encrypted.sav";
        const player_save data{"secret_nickname", 99, {4, 5}};

        expect_round_trip(path, data, true);

        const auto text = read_text(path);
        EXPECT_TRUE(text.starts_with(ENCRYPTED_PREFIX));
        EXPECT_EQ(text.find("secret_nickname"), std::string::npos);
    }
}

TEST_F(SaveLoadTests, EncryptionSwitching)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    const auto path = m_dir / "switching.sav";

    // Test 1: plain, then encrypted, then plain again on the same path
    {
        expect_round_trip(path, player_save{"plain", 1, {}});
        EXPECT_FALSE(read_text(path).starts_with(ENCRYPTED_PREFIX));

        expect_round_trip(path, player_save{"encrypted", 2, {}}, true);
        EXPECT_TRUE(read_text(path).starts_with(ENCRYPTED_PREFIX));

        expect_round_trip(path, player_save{"plain again", 3, {}});
        EXPECT_FALSE(read_text(path).starts_with(ENCRYPTED_PREFIX));
    }
}

TEST_F(SaveLoadTests, KeyAndFileMismatch)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    const player_save data{"nir", 42, {1}};

    const auto encrypted_path = m_dir / "encrypted.sav";
    expect_round_trip(encrypted_path, data, true);

    // Test 1: an encrypted save with another key
    expect_error(load<player_save>(encrypted_path, OTHER_KEY), error_code::decryption_failure);

    // Test 2: an encrypted save without a key
    {
        const auto result = load<player_save>(encrypted_path);

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::encryption_mismatch));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::load()"));
        EXPECT_TRUE(result.error().message.contains("pass the key"));
    }

    // Test 3: a changed byte in the magic
    {
        const auto path = m_dir / "changed_magic.sav";
        auto text = read_text(encrypted_path);
        text[0] = 'X';
        write_text(path, text);

        expect_error(load<player_save>(path, TEST_KEY), error_code::encryption_mismatch);
    }

    // Test 4: an empty file with a key
    {
        const auto path = m_dir / "empty.sav";
        write_text(path, "");

        expect_error(load<player_save>(path, TEST_KEY), error_code::encryption_mismatch);
    }

    // Test 5: a valid plain save swapped in for the encrypted one is not accepted
    {
        const auto saved = save(encrypted_path, player_save{"cheater", 999999, {}});
        ASSERT_TRUE(saved.has_value()) << saved.error().message;

        const auto result = load<player_save>(encrypted_path, TEST_KEY);

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::encryption_mismatch));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::load()"));
    }
}

TEST_F(SaveLoadTests, AllZeroKey)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    // Test 1: save refuses it and writes nothing
    {
        const auto path = m_dir / "zero.sav";
        expect_error(save(path, player_save{}, encryption_key{}), error_code::invalid_argument);
        EXPECT_FALSE(std::filesystem::exists(path));
        EXPECT_TRUE(temp_files(path).empty());
    }

    // Test 2: load refuses it for an encrypted file and for a plain one
    {
        const auto encrypted_path = m_dir / "encrypted.sav";
        expect_round_trip(encrypted_path, player_save{"nir", 1, {}}, true);
        expect_error(load<player_save>(encrypted_path, encryption_key{}), error_code::invalid_argument);

        const auto plain_path = m_dir / "plain.json";
        expect_round_trip(plain_path, player_save{"nir", 1, {}});
        expect_error(load<player_save>(plain_path, encryption_key{}), error_code::invalid_argument);
    }
}

TEST_F(SaveLoadTests, GoldenOldEncryptedSave)
{
    const auto path = m_dir / "golden.sav";
    write_text(path, GOLDEN_ENCRYPTED_SAVE);

    // Test 1: a save from the first datacoe format is rejected without a key, and the message says why
    {
        const auto result = load<player_save>(path);

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::encryption_mismatch));
        EXPECT_TRUE(result.error().message.contains("older datacoe versions"));
    }

    // Test 2: with a key it's rejected as an unsupported version
    if constexpr (DATACOE_ENCRYPTION)
    {
        const auto result = load<player_save>(path, TEST_KEY);

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::decryption_failure));
        EXPECT_TRUE(result.error().message.contains("unsupported encrypted save version"));
    }
}

TEST_F(SaveLoadTests, EncryptionDisabled)
{
    if constexpr (DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION to be off";

    // Test 1: asking for an encrypted save fails and nothing is written
    {
        const auto path = m_dir / "encrypted.sav";

        const auto result = save(path, player_save{"nir", 1, {}}, TEST_KEY);

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::encryption_failure));
        EXPECT_NE(result.error().message.find("DATACOE_ENCRYPTION"), std::string::npos);
        EXPECT_FALSE(std::filesystem::exists(path));
        EXPECT_TRUE(temp_files(path).empty());
    }

    // Test 2: loading an encrypted file with a key fails and names the option
    {
        const auto path = m_dir / "from_another_build.sav";
        write_text(path, ENCRYPTED_PREFIX + "anything");

        const auto result = load<player_save>(path, TEST_KEY);

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::decryption_failure));
        EXPECT_NE(result.error().message.find("DATACOE_ENCRYPTION"), std::string::npos);

        // Without a key it's a mismatch, like in a build with encryption
        expect_error(load<player_save>(path), error_code::encryption_mismatch);
    }

    // Test 3: a plain file with a key is a mismatch too
    {
        const auto path = m_dir / "plain.json";
        expect_round_trip(path, player_save{"nir", 1, {}});

        expect_error(load<player_save>(path, TEST_KEY), error_code::encryption_mismatch);
    }
}

//==============================================================================
//                              Missing and Extra Keys
//==============================================================================

TEST_F(SaveLoadTests, MissingAndExtraKeys)
{
    // Test 1: missing keys fall back to the defaults
    {
        const auto path = m_dir / "missing.json";
        write_text(path, R"({"nickname":"x"})");

        expect_loads(path, player_save{"x", 0, {}});
    }

    // Test 2: unknown keys are ignored
    {
        const auto path = m_dir / "extra.json";
        write_text(path, R"({"nickname":"x","highscore":3,"unlocked":[1],"from_the_future":true})");

        expect_loads(path, player_save{"x", 3, {1}});
    }
}

//==============================================================================
//                                 Error Mapping
//==============================================================================

TEST_F(SaveLoadTests, ErrorMapping)
{
    // Test 1: nonexistent file, the message carries the load prefix (internal I/O error)
    {
        const auto result = load<player_save>(m_dir / "missing.json");

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::file_not_found));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::load()"));
    }

    // Test 2: not JSON, the message carries the load prefix (parse error)
    {
        const auto path = m_dir / "not_json.json";
        write_text(path, "not json");

        const auto result = load<player_save>(path);

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::parse_failure));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::load()"));
    }

    // Test 3: JSON of the wrong shape
    {
        const auto array_path = m_dir / "array.json";
        write_text(array_path, "[1,2]");
        expect_error(load<player_save>(array_path), error_code::deserialization_failure);

        const auto type_path = m_dir / "wrong_type.json";
        write_text(type_path, R"({"highscore":"abc"})");
        expect_error(load<player_save>(type_path), error_code::deserialization_failure);
    }

    // Test 4: Encrypted, prefix plus garbage
    {
        const auto path = m_dir / "garbage.sav";
        write_text(path, ENCRYPTED_PREFIX + "!!! garbage !!!");

        expect_error(load<player_save>(path, TEST_KEY), error_code::decryption_failure);
    }

    // Test 5: to_json throws, the message carries the save prefix (serialization error)
    {
        const auto path = m_dir / "throwing.json";
        const auto result = save(path, throwing_save{});

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::serialization_failure));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::save()"));
        EXPECT_FALSE(std::filesystem::exists(path));
    }

    // Test 6: from_json throws on a valid file
    {
        const auto path = m_dir / "throwing_load.json";
        write_text(path, "{}");

        expect_error(load<throwing_save>(path), error_code::deserialization_failure);
    }

    // Test 7: invalid UTF-8, dump() throws in strict mode
    expect_error(save(m_dir / "utf8.json", player_save{"\xff", 1, {}}), error_code::serialization_failure);

    // Test 8: empty path
    expect_error(save(std::filesystem::path(), player_save{}), error_code::invalid_argument);
    expect_error(load<player_save>(std::filesystem::path()), error_code::invalid_argument);

    // Test 9: nonexistent directories are created, nested ones too
    expect_round_trip(m_dir / "missing_dir" / "nested" / "save.json", player_save{"nested", 1, {}});

    // Test 10: loading a directory
    expect_error(load<player_save>(m_dir.path()), error_code::file_read_failure);

    // Test 11: the default constructor throws on a valid file
    {
        const auto path = m_dir / "throwing_ctor.json";
        write_text(path, "{}");

        g_throw_in_ctor = true;
        expect_error(load<throwing_ctor_save>(path), error_code::deserialization_failure);
        g_throw_in_ctor = false;
    }

    // Test 12: the parent is a file, the message carries the save prefix (internal I/O error)
    {
        const auto parent = m_dir / "a_file";
        write_text(parent, "");

        const auto result = save(parent / "save.json", player_save{});

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::file_write_failure));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::save()"));
    }
}

//==============================================================================
//                          Failed Writes Keep the Old Save
//==============================================================================

TEST_F(SaveLoadTests, FailedWriteKeepsExistingSave)
{
    const player_save original{"original", 1, {1, 2}};

    // Test 1: serialization fails before the disk is touched
    {
        const auto path = m_dir / "bad_utf8.json";
        expect_round_trip(path, original);

        expect_error(save(path, player_save{"\xff", 2, {}}), error_code::serialization_failure);
        expect_loads(path, original);
        EXPECT_TRUE(temp_files(path).empty());
    }
}

TEST_F(SaveLoadTests, FailedWriteKeepsExistingEncryptedSave)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    const player_save original{"original", 1, {1, 2}};

    // Test 1: serialization fails before the disk is touched
    {
        const auto path = m_dir / "bad_utf8.sav";
        expect_round_trip(path, original, true);

        expect_error(save(path, player_save{"\xff", 2, {}}, TEST_KEY), error_code::serialization_failure);
        expect_loads(path, original, true);
        EXPECT_TRUE(temp_files(path).empty());
    }
}

//==============================================================================
//                       Encryption failures keep the old save
//==============================================================================

TEST_F(SaveLoadTests, FailedEncryptionKeepsExistingSave)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    const player_save original{"original", 1, {1, 2}};
    const auto path = m_dir / "save.sav";
    expect_round_trip(path, original, true);

    // Test 1: save fails to encrypt and the earlier save stays
    {
        const fail_point_guard guard(internal::fail_point::random_bytes);
        expect_error(save(path, player_save{"new", 2, {}}, TEST_KEY), error_code::encryption_failure);
    }
    expect_loads(path, original, true);
    EXPECT_TRUE(temp_files(path).empty());
}

//==============================================================================
//                              Symlinked Directory
//==============================================================================

TEST_F(SaveLoadTests, SaveThroughSymlinkedDirectory)
{
    std::error_code ec;
    const auto real = m_dir / "real";
    const auto link = m_dir / "link";
    std::filesystem::create_directory(real, ec);
    ASSERT_FALSE(ec) << ec.message();

    std::filesystem::create_directory_symlink(real, link, ec);
    if (ec) GTEST_SKIP() << "can't create a symlink: " << ec.message();

    // Test 1: the parent is the symlink itself
    {
        expect_round_trip(link / "save.json", player_save{"linked", 1, {}});
        EXPECT_TRUE(std::filesystem::exists(real / "save.json"));
        EXPECT_TRUE(std::filesystem::is_symlink(link));
    }

    // Test 2: a missing directory below the symlink is created in the real one
    {
        expect_round_trip(link / "nested" / "save.json", player_save{"nested", 2, {}});
        EXPECT_TRUE(std::filesystem::exists(real / "nested" / "save.json"));
        EXPECT_TRUE(std::filesystem::is_symlink(link));
    }
}

//==============================================================================
//                        Values That Can't Be Loaded Back
//==============================================================================

TEST_F(SaveLoadTests, UnloadableValueIsRejected)
{
    const auto path = m_dir / "measurement.json";
    const measurement_save good{1.5};

    const auto saved = save(path, good);
    ASSERT_TRUE(saved.has_value()) << saved.error().message;

    // Test 1: NaN is dumped as null, so the save is refused and the old one stays
    {
        const auto result = save(path, measurement_save{std::numeric_limits<double>::quiet_NaN()});

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::serialization_failure));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::save()"));
    }

    // Test 2: the first save still loads unchanged
    {
        const auto loaded = load<measurement_save>(path);
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(*loaded, good);
        EXPECT_TRUE(temp_files(path).empty());
    }
}

//==============================================================================
//                                Nesting Limit
//==============================================================================

TEST_F(SaveLoadTests, NestingLimit)
{
    // Test 1: 100 levels save and load, 101 fail and the old save stays
    expect_nesting_limit(m_dir / "nested.json", false);

    // Test 2: the same for an encrypted save
    if constexpr (DATACOE_ENCRYPTION) expect_nesting_limit(m_dir / "nested.sav", true);

    // Test 3: brackets in a string don't count, also around escaped quotes and backslashes
    {
        const std::string brackets(101, '[');
        expect_round_trip(m_dir / "brackets.json",
                          player_save{brackets + "\"" + brackets + "\\\"" + brackets + "\\", 1, {}});
    }

    // Test 4: many objects next to each other are not nested
    {
        const auto path = m_dir / "siblings.json";
        const json_save data{nlohmann::json(std::vector<nlohmann::json>(500, nlohmann::json::object()))};

        const auto saved = save(path, data);
        ASSERT_TRUE(saved.has_value()) << saved.error().message;

        const auto loaded = load<json_save>(path);
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(loaded->value, data.value);
    }
}

#ifdef __EMSCRIPTEN__
//==============================================================================
//                                Web Save Paths
//==============================================================================

TEST_F(SaveLoadTests, WebSavePaths)
{
    // Test 1: save and delete_save outside /datacoe/ fail and create nothing
    for (const std::filesystem::path path : {"/outside/save.json", "/datacoe/../outside/save.json",
                                             "/datacoe_other/save.json", "outside/save.json", "/datacoe/../x"})
    {
        SCOPED_TRACE(path.string());

        const auto saved = save(path, player_save{});
        ASSERT_NO_FATAL_FAILURE(expect_error(saved, error_code::invalid_argument));
        EXPECT_TRUE(saved.error().message.starts_with("datacoe::save()"));
        EXPECT_TRUE(saved.error().message.contains("use user_data_directory()"));

        const auto deleted = delete_save(path);
        ASSERT_NO_FATAL_FAILURE(expect_error(deleted, error_code::invalid_argument));
        EXPECT_TRUE(deleted.error().message.starts_with("datacoe::delete_save()"));
        EXPECT_TRUE(deleted.error().message.contains("use user_data_directory()"));

        EXPECT_FALSE(std::filesystem::exists(path));
        EXPECT_FALSE(std::filesystem::exists("/outside"));
        EXPECT_FALSE(std::filesystem::exists("/datacoe_other"));
    }

    // Test 2: load works outside, and delete_save leaves the file there
    {
        const auto path = std::filesystem::temp_directory_path() / "outside.json";
        write_text(path, GOLDEN_PLAIN_JSON);

        expect_loads(path, player_save{"golden", 7, {}});
        expect_error(delete_save(path), error_code::invalid_argument);
        EXPECT_TRUE(std::filesystem::exists(path));

        std::error_code ec;
        std::filesystem::remove(path, ec);
        expect_error(load<player_save>(path), error_code::file_not_found);
    }
}
#endif

#if DATACOE_LOGGING
//==============================================================================
//                              Quiet Save
//==============================================================================

// A failed folder flush and the macOS fsync fallback only warn, so the save result can't show them
TEST_F(SaveLoadTests, SaveLogsNoWarnings)
{
    std::expected<void, error> saved;
    std::string text;
    {
        const cout_capture capture;
        saved = save(m_dir / "save.json", player_save{"quiet", 1, {}});
        text = capture.text();
    }

    ASSERT_TRUE(saved.has_value()) << saved.error().message;
    EXPECT_EQ(text, "");
}
#endif

//==============================================================================
//                           Concurrent Save and Load
//==============================================================================

#ifndef __EMSCRIPTEN__
TEST_F(SaveLoadTests, ConcurrentSaveAndLoad)
{
    run_concurrent_save_and_load(m_dir, "concurrent.json", false);
}

TEST_F(SaveLoadTests, ConcurrentSaveAndLoadEncrypted)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    run_concurrent_save_and_load(m_dir, "concurrent.sav", true);
}
#endif

//==============================================================================
//                                 Async Save
//==============================================================================

TEST_F(SaveLoadTests, AsyncRoundTrip)
{
    // Test 1: plain
    {
        const auto path = m_dir / "plain.json";
        const player_save data{"nir", 42, {1, 2}};

        const auto saved = save_async(path, data).get();

        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        expect_loads(path, data);
    }

    // Test 2: encrypted
    if constexpr (DATACOE_ENCRYPTION)
    {
        const auto path = m_dir / "encrypted.sav";
        const player_save data{"nir", 42, {1, 2}};

        const auto saved = save_async(path, data, TEST_KEY).get();

        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        EXPECT_TRUE(read_text(path).starts_with(ENCRYPTED_PREFIX));
        expect_loads(path, data, true);
    }

#ifndef __EMSCRIPTEN__
    // Test 3: changing the struct and the key after the call doesn't change the save
    {
        const auto path = m_dir / "changed.sav";
        const player_save original{"original", 1, {1}};
        auto data = original;
        auto key = TEST_KEY;
        auto release = hold_work_queue();

        auto saving = DATACOE_ENCRYPTION ? save_async(path, data, key) : save_async(path, data);
        data = player_save{"changed", 2, {2}};
        key = OTHER_KEY;
        release.set_value();

        const auto saved = saving.get();
        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        expect_loads(path, original, DATACOE_ENCRYPTION);
    }
#endif
}

TEST_F(SaveLoadTests, AsyncOrder)
{
    // Test 1: the last of many saves to one path stays, and wait_for_pending waits for all of them
    {
        constexpr int SAVES = 50;
        const auto path = m_dir / "many.json";
        std::vector<std::future<std::expected<void, error>>> saving;

        for (int i = 0; i < SAVES; ++i)
            saving.push_back(save_async(path, make_payload(0, i)));
        wait_for_pending();

        for (auto &future : saving)
        {
            ASSERT_TRUE(is_ready(future));
            const auto saved = future.get();
            EXPECT_TRUE(saved.has_value()) << saved.error().message;
        }
        expect_loads(path, make_payload(0, SAVES - 1));
        EXPECT_TRUE(temp_files(path).empty());
    }

    const player_save big{std::string(4 * 1024 * 1024, 'x'), 1, {}};

    // Test 2: a save after a big async one stays
    {
        const auto path = m_dir / "save_after.json";
        const player_save second{"second", 2, {}};

        auto saving = save_async(path, big);
        const auto saved = save(path, second);

        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        EXPECT_TRUE(saving.get().has_value());
        expect_loads(path, second);
    }

    // Test 3: a load right after an async save sees the new data
    {
        const auto path = m_dir / "load_after.json";
        expect_round_trip(path, player_save{"old", 1, {}});

        auto saving = save_async(path, big);
        expect_loads(path, big);

        EXPECT_TRUE(saving.get().has_value());
    }
}

TEST_F(SaveLoadTests, AsyncErrors)
{
    // Test 1: a failed write reaches the future and the old save stays
    {
        const auto path = m_dir / "write_fails.json";
        const player_save original{"original", 1, {}};
        expect_round_trip(path, original);

        {
            const fail_point_guard guard(internal::fail_point::write_file);
            const auto result = save_async(path, player_save{"new", 2, {}}).get();

            ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::file_write_failure));
            EXPECT_TRUE(result.error().message.starts_with("datacoe::save_async()"));
        }
        expect_loads(path, original);
    }

    // Test 2: a NaN value reaches the future and the old save stays
    {
        const auto path = m_dir / "nan.json";
        const measurement_save good{1.5};
        const auto saved = save(path, good);
        ASSERT_TRUE(saved.has_value()) << saved.error().message;

        const auto result = save_async(path, measurement_save{std::numeric_limits<double>::quiet_NaN()}).get();

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::serialization_failure));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::save_async()"));

        const auto loaded = load<measurement_save>(path);
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(*loaded, good);
    }

    // Test 3: a path without a file name gives the same error code as save
    for (const auto &path : {std::filesystem::path(), m_dir / "dir" / ".."})
    {
        SCOPED_TRACE(path.string());
        const auto blocking = save(path, player_save{});
        ASSERT_FALSE(blocking.has_value());

        const auto result = save_async(path, player_save{}).get();

        ASSERT_NO_FATAL_FAILURE(expect_error(result, blocking.error().code));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::save_async()"));
    }
}

#ifndef __EMSCRIPTEN__
TEST_F(SaveLoadTests, AsyncRelativePath)
{
    const auto other = m_dir / "other";
    std::filesystem::create_directory(other);
    const current_path_guard guard(m_dir.path());
    ASSERT_FALSE(guard.error()) << guard.error().message();

    // Test 1: the save goes to the working folder of the call, not the one at the time of the write
    {
        auto release = hold_work_queue();

        auto saving = save_async("relative.json", player_save{"nir", 1, {}});
        std::filesystem::current_path(other);
        release.set_value();

        const auto saved = saving.get();
        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        EXPECT_TRUE(std::filesystem::exists(m_dir / "relative.json"));
        EXPECT_FALSE(std::filesystem::exists(other / "relative.json"));
    }

    // Test 2: the load reads from the working folder of the call, not the one at the time of the read
    {
        const player_save here{"here", 1, {}};
        ASSERT_NO_FATAL_FAILURE(expect_round_trip(m_dir / "relative_load.json", here));
        ASSERT_NO_FATAL_FAILURE(expect_round_trip(other / "relative_load.json", player_save{"there", 2, {}}));
        std::filesystem::current_path(m_dir.path());

        auto release = hold_work_queue();

        auto loading = load_async<player_save>("relative_load.json");
        std::filesystem::current_path(other);
        release.set_value();

        const auto loaded = loading.get();
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(*loaded, here);
    }
}
#endif

TEST_F(SaveLoadTests, AsyncWithoutThread)
{
    const auto path = m_dir / "save.json";
    const player_save data{"nir", 42, {}};
    internal::stop_work_thread();

    // Test 1: the save is done when the call returns
    {
        const fail_point_guard guard(internal::fail_point::thread_start);
        auto saving = save_async(path, data);

        ASSERT_TRUE(is_ready(saving));
        const auto saved = saving.get();
        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        expect_loads(path, data);
    }

    // Test 2: the load is done when the call returns
    {
        const fail_point_guard guard(internal::fail_point::thread_start);
        auto loading = load_async<player_save>(path);

        ASSERT_TRUE(is_ready(loading));
        const auto loaded = loading.get();
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(*loaded, data);
    }

#ifndef __EMSCRIPTEN__
    // Test 3: the next call starts the thread again
    {
        std::thread::id work_id;
        internal::queue_work([&work_id]() { work_id = std::this_thread::get_id(); });
        wait_for_pending();

        EXPECT_NE(work_id, std::thread::id());
        EXPECT_NE(work_id, std::this_thread::get_id());
    }
#endif
}

#if DATACOE_LOGGING && !defined(__EMSCRIPTEN__)
TEST_F(SaveLoadTests, FailedThreadStartLogsWarning)
{
    internal::stop_work_thread();
    std::string text;

    // Test 1: every failed call warns, not only the first
    {
        const cout_capture capture;
        const fail_point_guard guard(internal::fail_point::thread_start);
        for (int i = 0; i < 2; ++i)
            EXPECT_TRUE(save_async(m_dir / "save.json", player_save{}).get().has_value());
        text = capture.text();
    }

    const std::string warning = "could not start the work thread";
    const auto first = text.find(warning);
    ASSERT_NE(first, std::string::npos);
    EXPECT_NE(text.find(warning, first + 1), std::string::npos);
}
#endif

TEST_F(SaveLoadTests, AsyncQueuedTask)
{
    // Test 1: an exception from the work reaches the future
    {
        auto failing = internal::queue_task<int>([]() -> int { throw std::runtime_error("failing work"); });

        EXPECT_THROW(static_cast<void>(failing.get()), std::runtime_error);
    }

    // Test 2: what the work holds is freed once it has run, while the future is still alive
    {
        const auto held = std::make_shared<int>(1);
        auto running = internal::queue_task<int>([held]() { return *held; });
        wait_for_pending();

        EXPECT_EQ(held.use_count(), 1);
        EXPECT_EQ(running.get(), 1);
    }
}

//==============================================================================
//                                 Async Load
//==============================================================================

TEST_F(SaveLoadTests, AsyncLoadRoundTrip)
{
    // Test 1: plain
    {
        const auto path = m_dir / "plain.json";
        const player_save data{"nir", 42, {1, 2}};
        ASSERT_NO_FATAL_FAILURE(expect_round_trip(path, data));

        const auto loaded = load_async<player_save>(path).get();

        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(*loaded, data);
    }

    // Test 2: encrypted
    if constexpr (DATACOE_ENCRYPTION)
    {
        const auto path = m_dir / "encrypted.sav";
        const player_save data{"nir", 42, {1, 2}};
        ASSERT_NO_FATAL_FAILURE(expect_round_trip(path, data, true));

        const auto loaded = load_async<player_save>(path, TEST_KEY).get();

        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(*loaded, data);
    }

#ifndef __EMSCRIPTEN__
    // Test 3: changing the key after the call doesn't change the load
    if constexpr (DATACOE_ENCRYPTION)
    {
        const auto path = m_dir / "changed_key.sav";
        const player_save data{"nir", 42, {1, 2}};
        ASSERT_NO_FATAL_FAILURE(expect_round_trip(path, data, true));

        auto key = TEST_KEY;
        auto release = hold_work_queue();

        auto loading = load_async<player_save>(path, key);
        key = OTHER_KEY;
        release.set_value();

        const auto loaded = loading.get();
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        EXPECT_EQ(*loaded, data);
    }
#endif
}

TEST_F(SaveLoadTests, AsyncLoadOrder)
{
    const auto path = m_dir / "save.json";
    const player_save old_data{"old", 1, {}};
    const player_save new_data{"new", 2, {}};
    ASSERT_NO_FATAL_FAILURE(expect_round_trip(path, old_data));

#ifndef __EMSCRIPTEN__
    // Test 1: a load queued before a save sees the old data, one queued after it sees the new data
    {
        auto release = hold_work_queue();

        auto loading_before = load_async<player_save>(path);
        auto saving = save_async(path, new_data);
        auto loading_after = load_async<player_save>(path);
        release.set_value();

        const auto before = loading_before.get();
        ASSERT_TRUE(before.has_value()) << before.error().message;
        EXPECT_EQ(*before, old_data);

        const auto after = loading_after.get();
        ASSERT_TRUE(after.has_value()) << after.error().message;
        EXPECT_EQ(*after, new_data);
        EXPECT_TRUE(saving.get().has_value());
    }

    // Test 2: load waits for a queued load
    {
        auto release = hold_work_queue();
        auto loading = load_async<player_save>(path);

        const std::jthread releaser(
            [&release]
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                release.set_value();
            });
        const auto loaded = load<player_save>(path);

        EXPECT_TRUE(is_ready(loading));
        EXPECT_TRUE(loaded.has_value()) << loaded.error().message;
    }
#endif

    // Test 3: wait_for_pending waits for all the loads
    {
        constexpr int LOADS = 50;
        ASSERT_NO_FATAL_FAILURE(expect_round_trip(path, new_data));
        std::vector<std::future<std::expected<player_save, error>>> loading;

        for (int i = 0; i < LOADS; ++i)
            loading.push_back(load_async<player_save>(path));
        wait_for_pending();

        for (auto &future : loading)
        {
            ASSERT_TRUE(is_ready(future));
            const auto loaded = future.get();
            ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
            EXPECT_EQ(*loaded, new_data);
        }
    }
}

TEST_F(SaveLoadTests, AsyncLoadErrors)
{
    const auto expect_async_error = [](const std::filesystem::path &path, error_code code)
    {
        SCOPED_TRACE(path.string());
        const auto result = load_async<player_save>(path).get();

        ASSERT_NO_FATAL_FAILURE(expect_error(result, code));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::load_async()")) << result.error().message;
    };

    // Test 1: nonexistent file
    expect_async_error(m_dir / "missing.json", error_code::file_not_found);

    // Test 2: not JSON
    {
        const auto path = m_dir / "not_json.json";
        write_text(path, "not json");

        expect_async_error(path, error_code::parse_failure);
    }

    // Test 3: an encrypted file without a key
    {
        const auto path = m_dir / "encrypted.sav";
        write_text(path, ENCRYPTED_PREFIX + "anything");

        expect_async_error(path, error_code::encryption_mismatch);
    }

    // Test 4: a path without a file name gives the same error code as load
    for (const auto &path : {std::filesystem::path(), m_dir / "dir" / ".."})
    {
        const auto blocking = load<player_save>(path);
        ASSERT_FALSE(blocking.has_value());

        expect_async_error(path, blocking.error().code);
    }
}

#ifndef __EMSCRIPTEN__
TEST_F(SaveLoadTests, ConcurrentAsyncSaveAndLoad)
{
    constexpr int THREAD_COUNT = 4;
    constexpr int ITERATIONS = 25;

    const auto shared_path = m_dir / "shared.json";
    ASSERT_NO_FATAL_FAILURE(expect_round_trip(shared_path, make_payload(0, 0)));

    std::atomic<bool> go = false;
    std::vector<thread_result> results(THREAD_COUNT);
    std::vector<std::jthread> threads;

    for (int t = 0; t < THREAD_COUNT; ++t)
    {
        threads.emplace_back(
            [&, t]
            {
                while (!go)
                    std::this_thread::yield();
                auto &result = results[static_cast<std::size_t>(t)];
                const auto own_path = m_dir / std::format("own_{}.json", t);

                for (int i = 0; i < ITERATIONS; ++i)
                {
                    const auto data = make_payload(t, i);
                    auto saving_own = save_async(own_path, data);
                    auto loading_own = load_async<player_save>(own_path);
                    auto saving_shared = save_async(shared_path, data);
                    auto loading_shared = load_async<player_save>(shared_path);
                    const auto saved = save(shared_path, data);
                    const auto loaded = load<player_save>(shared_path);
                    wait_for_pending();

                    const auto own = loading_own.get();
                    const auto shared = loading_shared.get();
                    if (saving_own.get() && saving_shared.get() && saved && own && *own == data && shared &&
                        is_consistent(*shared) && loaded && is_consistent(*loaded))
                        ++result.ok_count;
                    else if (result.first_problem.empty())
                        result.first_problem =
                            std::format("iteration {}: {}", i, own ? "wrong result" : own.error().message);
                }
            });
    }

    go = true;
    for (auto &thread : threads)
        thread.join();

    for (const auto &result : results)
        EXPECT_EQ(result.ok_count, ITERATIONS) << result.first_problem;
}
#endif

//==============================================================================
//                                 Delete Save
//==============================================================================

TEST_F(SaveLoadTests, DeleteSave)
{
    const player_save data{"nir", 1, {}};

    // Test 1: a deleted save loads as file_not_found, and the path can be saved to again
    {
        const auto path = m_dir / "save.json";
        expect_round_trip(path, data);

        const auto result = delete_save(path);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        expect_error(load<player_save>(path), error_code::file_not_found);

        expect_round_trip(path, data);
    }

    // Test 2: a missing save, the message carries the delete prefix
    {
        const auto result = delete_save(m_dir / "missing.json");

        ASSERT_NO_FATAL_FAILURE(expect_error(result, error_code::file_not_found));
        EXPECT_TRUE(result.error().message.starts_with("datacoe::delete_save()"));
    }

#ifndef __EMSCRIPTEN__
    // Test 3: a queued save doesn't bring the file back
    {
        const auto path = m_dir / "queued.json";
        auto release = hold_work_queue();
        auto saved = save_async(path, data);
        std::jthread releaser(
            [&release]
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                release.set_value();
            });

        const auto result = delete_save(path);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_TRUE(saved.get().has_value());
        EXPECT_FALSE(std::filesystem::exists(path));
    }
#endif

    // Test 4: an encrypted save is deleted without the key
    if constexpr (DATACOE_ENCRYPTION)
    {
        const auto path = m_dir / "encrypted.sav";
        expect_round_trip(path, data, true);

        const auto result = delete_save(path);
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_FALSE(std::filesystem::exists(path));
    }
}
