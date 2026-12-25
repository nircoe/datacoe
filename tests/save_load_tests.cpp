#include <datacoe/save_load.hpp>
#include <datacoe_config.hpp>
#include <support/test_support.hpp>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <atomic>
#include <climits>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if DATACOE_LOGGING
    #include <logcoe.hpp>
#endif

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

    constexpr int WRITER_COUNT = 4;
    constexpr int READER_COUNT = 4;
    constexpr int SAVES_PER_WRITER = 50;
    constexpr int SEQUENCE_SPAN = 1000;
    constexpr std::size_t PAYLOAD_SIZE = 3000;

    player_save make_payload(int writer, int sequence)
    {
        const int value = writer * SEQUENCE_SPAN + sequence;
        return player_save{std::format("writer_{}_{}", writer, sequence), value, std::vector<int>(PAYLOAD_SIZE, value)};
    }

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
} // namespace

//==============================================================================
//                    SaveLoadTests - save and load API tests
//==============================================================================

class SaveLoadTests : public ::testing::Test
{
protected:
    temp_dir m_dir;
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

#if DATACOE_LOGGING
//==============================================================================
//                              Quiet Save
//==============================================================================

// A failed folder flush and the macOS fsync fallback only warn, so the save result can't show them
TEST_F(SaveLoadTests, SaveLogsNoWarnings)
{
    std::ostringstream output;
    logcoe::initialize(logcoe::LogLevel::WARNING);
    logcoe::setConsoleOutput(output);

    const auto saved = save(m_dir / "save.json", player_save{"quiet", 1, {}});
    logcoe::shutdown();

    ASSERT_TRUE(saved.has_value()) << saved.error().message;
    EXPECT_EQ(output.str(), "");
}
#endif

//==============================================================================
//                           Concurrent Save and Load
//==============================================================================

TEST_F(SaveLoadTests, ConcurrentSaveAndLoad)
{
    run_concurrent_save_and_load(m_dir, "concurrent.json", false);
}

TEST_F(SaveLoadTests, ConcurrentSaveAndLoadEncrypted)
{
    if constexpr (!DATACOE_ENCRYPTION) GTEST_SKIP() << "needs DATACOE_ENCRYPTION";

    run_concurrent_save_and_load(m_dir, "concurrent.sav", true);
}
