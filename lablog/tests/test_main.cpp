#include "lablog/lablog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace fs = std::filesystem;
using lablog::label_t;
using lablog::logger;
using lablog::value_t;

namespace {

struct test_case {
    const char* name;
    std::function<void()> run;
};

std::vector<test_case>& tests() {
    static std::vector<test_case> value;
    return value;
}

struct registration {
    registration(const char* name, std::function<void()> function) {
        tests().push_back({name, std::move(function)});
    }
};

#define TEST(name)                       \
    void name();                         \
    registration reg_##name(#name, name); \
    void name()

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            throw std::runtime_error(std::string("check failed: ") + #condition + \
                                     " at line " + std::to_string(__LINE__));    \
        }                                                                       \
    } while (false)

class temp_directory {
public:
    temp_directory() {
        static std::uint64_t counter = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() /
                ("lablog_test_" + std::to_string(stamp) + "_" +
                 std::to_string(++counter));
        fs::create_directories(path_);
    }
    ~temp_directory() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

std::vector<std::uint8_t> read_bytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    CHECK(static_cast<bool>(input));
    input.seekg(0, std::ios::end);
    const auto length = input.tellg();
    CHECK(length >= 0);
    input.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> result(static_cast<std::size_t>(length));
    if (!result.empty()) {
        input.read(reinterpret_cast<char*>(result.data()),
                   static_cast<std::streamsize>(result.size()));
        CHECK(static_cast<bool>(input));
    }
    return result;
}

void write_bytes(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    CHECK(static_cast<bool>(output));
    if (!bytes.empty()) {
        output.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
    }
    CHECK(static_cast<bool>(output));
}

std::vector<std::uint8_t> from_hex(const std::string& hex) {
    std::vector<std::uint8_t> bytes;
    std::string token;
    for (char ch : hex) {
        if (ch == ' ') {
            if (!token.empty()) {
                bytes.push_back(static_cast<std::uint8_t>(std::stoul(token, nullptr, 16)));
                token.clear();
            }
        } else {
            token.push_back(ch);
        }
    }
    if (!token.empty()) {
        bytes.push_back(static_cast<std::uint8_t>(std::stoul(token, nullptr, 16)));
    }
    return bytes;
}

std::vector<std::uint8_t> expected_header() {
    return from_hex("4C 41 42 4C 01 00 00 00 00 00 00 00 00 00 00 00");
}

void check_same_state(logger& db, const std::map<label_t, value_t>& model) {
    CHECK(db.size() == model.size());
    for (const auto& [key, value] : model) {
        CHECK(db.read(key) == value);
    }
    std::vector<logger::item_type> actual;
    for (auto it = db.begin(); it != db.end(); ++it) {
        actual.push_back(*it);
    }
    std::vector<logger::item_type> expected(model.begin(), model.end());
    CHECK(actual == expected);
}

TEST(test_01_record_read_erase_and_missing_key) {
    temp_directory dir;
    logger db(dir.path());
    CHECK(!db.record("temp", {10, 11}).has_value());
    CHECK(db.read("temp") == value_t({10, 11}));
    CHECK(db.record("temp", {20}) == value_t({10, 11}));
    CHECK(db.read("temp") == value_t({20}));
    CHECK(db.erase("temp") == value_t({20}));
    CHECK(!db.read("temp").has_value());
    CHECK(!db.erase("missing").has_value());
    CHECK(db.size() == 0);
}

TEST(test_02_size_after_mutations) {
    temp_directory dir;
    logger db(dir.path());
    db.record("a", {1});
    db.record("b", {2});
    CHECK(db.size() == 2);
    db.erase("a");
    CHECK(db.size() == 1);
    db.record("c", {3});
    CHECK(db.size() == 2);
}

TEST(test_03_reopen_and_tombstone) {
    temp_directory dir;
    {
        logger db(dir.path());
        db.record("alive", {7, 8});
        db.record("gone", {9});
        db.erase("gone");
    }
    logger reopened(dir.path());
    CHECK(reopened.read("alive") == value_t({7, 8}));
    CHECK(!reopened.read("gone").has_value());
}

TEST(test_04_iterator_is_sorted) {
    temp_directory dir;
    logger db(dir.path());
    db.record("zeta", {1});
    db.record("alpha", {2});
    db.record("middle", {3});
    std::vector<label_t> keys;
    for (auto it = db.begin(); it != db.end(); ++it) {
        keys.push_back((*it).first);
    }
    CHECK(keys == std::vector<label_t>({"alpha", "middle", "zeta"}));
}

TEST(test_05_range_boundaries) {
    temp_directory dir;
    logger db(dir.path());
    db.record("alpha", {1});
    db.record("beta", {2});
    db.record("delta", {3});
    db.record("epsilon", {4});
    db.record("gamma", {5});
    const auto values = db.range("beta", "gamma");
    CHECK(values.size() == 3);
    CHECK(values[0].first == "beta");
    CHECK(values[1].first == "delta");
    CHECK(values[2].first == "epsilon");
    CHECK(db.range("delta", "delta").empty());
    CHECK(db.range("bb", "bc").empty());
    CHECK(db.range("gamma", "z").size() == 1);
}

TEST(test_06_iterator_snapshot_and_deleted_key_rule) {
    temp_directory dir;
    logger db(dir.path());
    db.record("a", {1});
    db.record("b", {2});
    auto it = db.begin();
    CHECK((*it).first == "a");
    db.erase("b");
    db.record("c", {3});
    ++it;
    CHECK(it == db.end()); // deleted keys are skipped; keys added later are not in snapshot
}

TEST(test_07_crc32_vectors) {
    const std::string empty;
    const std::string digits = "123456789";
    const std::string sentence = "The quick brown fox jumps over the lazy dog";
    auto bytes = [](const std::string& text) {
        return std::vector<std::uint8_t>(text.begin(), text.end());
    };
    CHECK(lablog::crc32(bytes(empty)) == 0x00000000U);
    CHECK(lablog::crc32(bytes(digits)) == 0xCBF43926U);
    CHECK(lablog::crc32(bytes(sentence)) == 0x414FA339U);
}

TEST(test_08_unknown_version_throws_specific_error) {
    temp_directory dir;
    auto header = expected_header();
    header[4] = 2;
    write_bytes(dir.path() / "journal.bin", header);
    bool caught = false;
    try {
        logger db(dir.path());
    } catch (const lablog::unknown_version&) {
        caught = true;
    }
    CHECK(caught);
}

TEST(test_09_control_sequences_byte_for_byte) {
    temp_directory dir;
    {
        logger db(dir.path());
        db.record("t1", {42});
    }
    const auto expected_one = from_hex(
        "4C 41 42 4C 01 00 00 00 00 00 00 00 00 00 00 00 "
        "0F 00 00 00 "
        "01 02 00 00 00 74 31 01 00 00 00 2A 00 00 00 "
        "15 A2 8B 4A 00");
    CHECK(read_bytes(dir.path() / "journal.bin") == expected_one);
    {
        logger db(dir.path());
        CHECK(db.erase("t1") == value_t({42}));
    }
    const auto expected_two = from_hex(
        "4C 41 42 4C 01 00 00 00 00 00 00 00 00 00 00 00 "
        "0F 00 00 00 "
        "01 02 00 00 00 74 31 01 00 00 00 2A 00 00 00 "
        "15 A2 8B 4A 00 "
        "07 00 00 00 "
        "02 02 00 00 00 74 31 "
        "94 D3 B6 5D 00");
    CHECK(read_bytes(dir.path() / "journal.bin") == expected_two);
    logger reopened(dir.path());
    CHECK(!reopened.read("t1").has_value());
}

TEST(test_10_zero_byte_journal_is_initialized) {
    temp_directory dir;
    write_bytes(dir.path() / "journal.bin", {});
    logger db(dir.path());
    CHECK(db.size() == 0);
    CHECK(read_bytes(dir.path() / "journal.bin") == expected_header());
}

TEST(test_11_three_truncated_tail_shapes) {
    for (const std::size_t cut : {std::size_t{1}, std::size_t{12}, std::size_t{25}}) {
        temp_directory dir;
        {
            logger db(dir.path());
            db.record("a", {1});
            db.record("b", {2});
            db.record("c", {3});
        }
        auto bytes = read_bytes(dir.path() / "journal.bin");
        CHECK(bytes.size() > cut);
        bytes.resize(bytes.size() - cut);
        write_bytes(dir.path() / "journal.bin", bytes);
        logger reopened(dir.path());
        CHECK(reopened.read("a") == value_t({1}));
        if (cut < 25) {
            CHECK(reopened.read("b") == value_t({2}));
        } else {
            CHECK(!reopened.read("b").has_value());
        }
        CHECK(!reopened.read("c").has_value());
    }
}

TEST(test_12_corrupt_record_and_all_later_records_are_discarded) {
    temp_directory dir;
    {
        logger db(dir.path());
        db.record("a", {1});
        db.record("b", {2});
        db.record("c", {3});
    }
    auto bytes = read_bytes(dir.path() / "journal.bin");
    // The second record begins at byte 40; byte 48 is in its payload.
    bytes[48] ^= 0x40U;
    write_bytes(dir.path() / "journal.bin", bytes);
    logger reopened(dir.path());
    CHECK(reopened.read("a") == value_t({1}));
    CHECK(!reopened.read("b").has_value());
    CHECK(!reopened.read("c").has_value());
}

TEST(test_13_random_garbage_never_crashes) {
    std::mt19937 generator(123456U);
    for (int run = 0; run < 100; ++run) {
        temp_directory dir;
        std::vector<std::uint8_t> bytes(100);
        for (auto& byte : bytes) {
            byte = static_cast<std::uint8_t>(generator() & 0xFFU);
        }
        write_bytes(dir.path() / "journal.bin", bytes);
        bool opened = false;
        try {
            logger db(dir.path());
            opened = true;
        } catch (const lablog::error&) {
            opened = false;
        }
        (void)opened; // Either a valid-looking partial recovery or lablog::error is allowed.
    }
}

TEST(test_14_summary_with_one_hundred_records) {
    temp_directory dir;
    {
        logger db(dir.path());
        for (int i = 0; i < 100; ++i) {
            db.record("key_" + std::to_string(i), {i, -i});
        }
        db.summary();
        CHECK(fs::exists(dir.path() / "summary.bin"));
        CHECK(db.journal_size() == 16);
    }
    logger reopened(dir.path());
    CHECK(reopened.size() == 100);
    CHECK(reopened.read("key_42") == value_t({42, -42}));
}

TEST(test_15_summary_then_new_journal_operations) {
    temp_directory dir;
    {
        logger db(dir.path());
        db.record("keep", {1});
        db.record("remove", {2});
        db.summary();
        db.record("keep", {3});
        db.erase("remove");
        db.record("new", {4});
    }
    logger reopened(dir.path());
    CHECK(reopened.read("keep") == value_t({3}));
    CHECK(!reopened.read("remove").has_value());
    CHECK(reopened.read("new") == value_t({4}));
}

TEST(test_16_auto_compaction_at_sixty_four_kib) {
    temp_directory dir;
    value_t large(9000, 7);
    {
        logger db(dir.path());
        db.record("large_a", large);
        CHECK(db.journal_size() > 16);
        db.record("large_b", large);
        CHECK(db.journal_size() == 16);
        CHECK(db.size() == 2);
    }
    logger reopened(dir.path());
    CHECK(reopened.read("large_a") == large);
    CHECK(reopened.read("large_b") == large);
}

TEST(test_17_lru_eviction_keeps_disk_value) {
    temp_directory dir;
    lablog::config cfg;
    cfg.ram_limit = 5; // one-byte label + one int32 value
    logger db(dir.path(), cfg);
    db.record("a", {1});
    db.record("b", {2});
    db.record("c", {3});
    CHECK(db.size() == 3);
    CHECK(db.read("a") == value_t({1}));
    CHECK(db.read("b") == value_t({2}));
    CHECK(db.read("c") == value_t({3}));
}

TEST(test_18_lru_order_is_least_recently_used_first_at_tail) {
    temp_directory dir;
    lablog::config cfg;
    cfg.ram_limit = 10;
    logger db(dir.path(), cfg);
    db.record("a", {1});
    db.record("b", {2});
    CHECK(db.cache_order_for_tests() == std::vector<label_t>({"b", "a"}));
    CHECK(db.read("a") == value_t({1}));
    CHECK(db.cache_order_for_tests() == std::vector<label_t>({"a", "b"}));
    db.record("c", {3});
    CHECK(db.cache_order_for_tests() == std::vector<label_t>({"c", "a"}));
}

TEST(test_19_io_error_for_path_below_regular_file) {
    temp_directory dir;
    const auto not_a_directory = dir.path() / "file";
    write_bytes(not_a_directory, {1, 2, 3});
    bool caught = false;
    try {
        logger db(not_a_directory / "database");
    } catch (const lablog::io_error&) {
        caught = true;
    }
    CHECK(caught);
}

TEST(test_20_all_errors_share_base_class) {
    static_assert(std::is_base_of_v<lablog::error, lablog::io_error>);
    static_assert(std::is_base_of_v<lablog::error, lablog::corrupt_error>);
    static_assert(std::is_base_of_v<lablog::corrupt_error, lablog::unknown_version>);
    bool caught = false;
    try {
        throw lablog::unknown_version("test", 4);
    } catch (const std::exception&) {
        caught = true;
    }
    CHECK(caught);
}

TEST(test_21_model_based_random_operations_and_reopen) {
    for (const std::uint32_t seed : {11U, 22U, 33U}) {
        temp_directory dir;
        std::map<label_t, value_t> model;
        {
            logger db(dir.path());
            std::mt19937 generator(seed);
            for (int operation = 0; operation < 2000; ++operation) {
                const label_t key = "k" + std::to_string(generator() % 40U);
                const unsigned kind = static_cast<unsigned>(generator() % 3U);
                if (kind == 0U) {
                    value_t value{static_cast<std::int32_t>(generator() % 1000U),
                                  -static_cast<std::int32_t>(generator() % 500U)};
                    const auto old = db.record(key, value);
                    const auto found = model.find(key);
                    if (found == model.end()) {
                        CHECK(!old.has_value());
                    } else {
                        CHECK(old == found->second);
                    }
                    model[key] = value;
                } else if (kind == 1U) {
                    const auto removed = db.erase(key);
                    const auto found = model.find(key);
                    if (found == model.end()) {
                        CHECK(!removed.has_value());
                    } else {
                        CHECK(removed == found->second);
                        model.erase(found);
                    }
                } else {
                    CHECK(db.read(key) == (model.count(key) ?
                                               std::optional<value_t>(model.at(key)) :
                                               std::nullopt));
                }
                CHECK(db.size() == model.size());
                if (operation % 100 == 0) {
                    check_same_state(db, model);
                }
            }
            check_same_state(db, model);
        }
        logger reopened(dir.path());
        check_same_state(reopened, model);
    }
}

TEST(test_22_crash_injection_partial_record_is_discarded) {
    temp_directory dir;
    {
        logger db(dir.path());
        db.record("stable", {1});
    }
    {
        lablog::config cfg;
        cfg.fail_after_bytes = 8;
        logger db(dir.path(), cfg);
        bool caught = false;
        try {
            db.record("broken", {2});
        } catch (const lablog::io_error&) {
            caught = true;
        }
        CHECK(caught);
    }
    logger reopened(dir.path());
    CHECK(reopened.read("stable") == value_t({1}));
    CHECK(!reopened.read("broken").has_value());
}

TEST(test_23_crash_after_complete_write_without_group_fsync) {
    temp_directory dir;
    lablog::config cfg;
    cfg.fsync_every = 4;
    cfg.fail_after_bytes = 24; // Complete R=3 frame for one-byte label + one int32.
    {
        logger db(dir.path(), cfg);
        bool caught = false;
        try {
            db.record("x", {9});
        } catch (const lablog::io_error&) {
            caught = true;
        }
        CHECK(caught);
    }
    logger reopened(dir.path());
    // A complete, un-fsynced write may still be visible after a process-level test.
    CHECK(reopened.read("x") == value_t({9}));
}

TEST(test_24_crash_after_complete_write_with_fsync) {
    temp_directory dir;
    lablog::config cfg;
    cfg.fsync_every = 1;
    cfg.fail_after_bytes = 24;
    {
        logger db(dir.path(), cfg);
        bool caught = false;
        try {
            db.record("x", {9});
        } catch (const lablog::io_error&) {
            caught = true;
        }
        CHECK(caught);
    }
    logger reopened(dir.path());
    CHECK(reopened.read("x") == value_t({9}));
}


TEST(test_25_recovery_after_summary_rename_before_journal_reset) {
    temp_directory dir;
    std::vector<std::uint8_t> old_journal;
    {
        logger db(dir.path());
        db.record("alive", {1});
        db.record("removed", {2});
        db.erase("removed");
    }
    old_journal = read_bytes(dir.path() / "journal.bin");
    {
        logger db(dir.path());
        db.summary();
        CHECK(db.journal_size() == 16);
    }
    // Emulate the crash window: new summary is installed, old journal remains.
    write_bytes(dir.path() / "journal.bin", old_journal);
    logger reopened(dir.path());
    CHECK(reopened.read("alive") == value_t({1}));
    CHECK(!reopened.read("removed").has_value());
}

TEST(test_26_vector_larger_than_one_million_elements_roundtrips) {
    temp_directory dir;
    value_t large_value(1'000'001);
    for (std::size_t i = 0; i < large_value.size(); ++i) {
        large_value[i] = static_cast<std::int32_t>(i % 1000);
    }
    {
        logger db(dir.path());
        CHECK(!db.record("large", large_value).has_value());
        CHECK(db.read("large") == large_value);
    }
    logger reopened(dir.path());
    CHECK(reopened.read("large") == large_value);
}

} // namespace

int main() {
    std::size_t passed = 0;
    std::size_t failed = 0;
    for (const auto& test : tests()) {
        try {
            test.run();
            ++passed;
            std::cout << "[PASS] " << test.name << '\n';
        } catch (const std::exception& exception) {
            ++failed;
            std::cerr << "[FAIL] " << test.name << ": " << exception.what() << '\n';
        }
    }
    std::cout << "\nPassed: " << passed << ", failed: " << failed << '\n';
    return failed == 0 ? 0 : 1;
}
