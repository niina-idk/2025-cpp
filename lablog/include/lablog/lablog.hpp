#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <list>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

namespace lablog {

using label_t = std::string;
using value_t = std::vector<std::int32_t>;

class error : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class io_error : public error {
public:
    io_error(const std::string& message, int error_code);
    int code() const noexcept;

private:
    int error_code_;
};

class corrupt_error : public error {
public:
    corrupt_error(const std::string& message, std::uint64_t offset);
    std::uint64_t offset() const noexcept;

private:
    std::uint64_t offset_;
};

class unknown_version : public corrupt_error {
public:
    unknown_version(const std::string& message, std::uint64_t offset);
};

struct config {
    std::size_t ram_limit = 1024 * 1024;
    std::size_t fsync_every = 4;

    // Test-only fault injection: the next append writes this many bytes,
    // then throws io_error. Leave empty in normal use.
    std::optional<std::size_t> fail_after_bytes;
};

class logger {
public:
    using item_type = std::pair<label_t, value_t>;

    class iterator {
    public:
        using iterator_category = std::input_iterator_tag;
        using value_type = item_type;
        using difference_type = std::ptrdiff_t;

        iterator() = default;
        value_type operator*() const;
        iterator& operator++();
        iterator operator++(int);
        bool operator==(const iterator& other) const;
        bool operator!=(const iterator& other) const;

    private:
        friend class logger;
        iterator(const logger* owner, std::vector<label_t> keys,
                 std::size_t index);
        explicit iterator(const logger* owner, bool at_end);
        void skip_removed();

        const logger* owner_ = nullptr;
        std::vector<label_t> keys_;
        std::size_t index_ = 0;
        bool at_end_ = true;
    };

    explicit logger(std::filesystem::path directory, config cfg = {});
    ~logger() noexcept;

    logger(const logger&) = delete;
    logger& operator=(const logger&) = delete;
    logger(logger&&) = delete;
    logger& operator=(logger&&) = delete;

    std::optional<value_t> record(label_t label, value_t value);
    std::optional<value_t> read(const label_t& label) const;
    std::optional<value_t> erase(const label_t& label);

    std::size_t size() const noexcept;
    std::size_t journal_size() const;

    iterator begin() const;
    iterator end() const;
    std::vector<item_type> range(const label_t& from,
                                 const label_t& to) const;

    void summary();
    void compact();

    // Diagnostic accessor used only by the LRU unit test.
    std::vector<label_t> cache_order_for_tests() const;

private:
    enum class file_kind { journal, summary };

    struct location {
        file_kind file = file_kind::journal;
        std::uint64_t record_offset = 0;
        std::uint32_t payload_size = 0;
    };

    struct cache_entry {
        value_t value;
        std::list<label_t>::iterator position;
        std::size_t bytes = 0;
    };

    void initialize_files();
    void recover();
    void recover_summary();
    void recover_journal();
    void repair_journal(std::uint64_t valid_size);

    std::optional<value_t> read_live(const label_t& label) const;
    value_t load_value(const label_t& label, const location& where) const;
    void cache_value(const label_t& label, value_t value) const;
    void touch_cache(const label_t& label) const;
    void remove_from_cache(const label_t& label) const;
    bool is_live(const label_t& label) const;
    std::size_t cache_bytes_for(const label_t& label,
                               const value_t& value) const;

    location append_record(const label_t& label, const value_t& value);
    void append_erase(const label_t& label);
    void append_payload(const std::vector<std::uint8_t>& payload,
                        std::uint64_t* record_offset);
    void sync_journal();
    void ensure_healthy() const;
    void maybe_auto_compact();

    std::filesystem::path directory_;
    std::filesystem::path journal_path_;
    std::filesystem::path summary_path_;
    config config_;

    std::map<label_t, location> entries_;
    mutable std::unordered_map<label_t, cache_entry> cache_;
    mutable std::list<label_t> lru_;
    mutable std::size_t cache_bytes_ = 0;

    std::uint64_t journal_end_ = 16;
    std::size_t pending_sync_ = 0;
    bool poisoned_ = false;
    bool fault_used_ = false;
};

std::uint32_t crc32(const std::vector<std::uint8_t>& bytes);

} // namespace lablog
