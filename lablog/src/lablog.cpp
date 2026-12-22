#include "lablog/lablog.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <limits>
#include <map>
#include <system_error>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <unordered_map>

namespace lablog {
namespace {

constexpr std::array<std::uint8_t, 16> kHeader{
    'L', 'A', 'B', 'L', 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
constexpr std::uint32_t kMaxPayload = 16U * 1024U * 1024U;
constexpr std::uint64_t kMaxFileSize = 256ULL * 1024ULL * 1024ULL;
constexpr std::size_t kAutoCompactBytes = 64U * 1024U;
constexpr std::uint8_t kRecord = 0x01;
constexpr std::uint8_t kErase = 0x02;

class fd_handle {
public:
    explicit fd_handle(int fd = -1) : fd_(fd) {}
    ~fd_handle() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }
    fd_handle(const fd_handle&) = delete;
    fd_handle& operator=(const fd_handle&) = delete;
    int get() const { return fd_; }

private:
    int fd_;
};

[[noreturn]] void throw_io(const std::string& action) {
    const int saved_errno = errno;
    throw io_error(action + ": " + std::strerror(saved_errno), saved_errno);
}

void sync_path(const std::filesystem::path& path) {
    fd_handle fd(::open(path.c_str(), O_RDONLY));
    if (fd.get() < 0) {
        throw_io("open for fsync failed");
    }
    if (::fsync(fd.get()) != 0) {
        throw_io("fsync failed");
    }
}

void sync_directory(const std::filesystem::path& path) {
#ifdef O_DIRECTORY
    fd_handle fd(::open(path.c_str(), O_RDONLY | O_DIRECTORY));
#else
    fd_handle fd(::open(path.c_str(), O_RDONLY));
#endif
    if (fd.get() < 0) {
        throw_io("open directory failed");
    }
    if (::fsync(fd.get()) != 0) {
        throw_io("directory fsync failed");
    }
}

std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw io_error("cannot open file for reading: " + path.string(), errno);
    }
    input.seekg(0, std::ios::end);
    const std::streamoff length = input.tellg();
    if (length < 0 || static_cast<std::uint64_t>(length) > kMaxFileSize) {
        throw corrupt_error("file is too large or has invalid size", 0);
    }
    input.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    if (!bytes.empty()) {
        input.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        if (!input) {
            throw io_error("failed to read file: " + path.string(), errno);
        }
    }
    return bytes;
}

std::uint32_t get_u32(const std::vector<std::uint8_t>& bytes,
                      std::size_t position) {
    return static_cast<std::uint32_t>(bytes[position]) |
           (static_cast<std::uint32_t>(bytes[position + 1]) << 8U) |
           (static_cast<std::uint32_t>(bytes[position + 2]) << 16U) |
           (static_cast<std::uint32_t>(bytes[position + 3]) << 24U);
}

void put_u32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
}

void put_i32(std::vector<std::uint8_t>& bytes, std::int32_t value) {
    put_u32(bytes, static_cast<std::uint32_t>(value));
}

std::int32_t get_i32(const std::vector<std::uint8_t>& bytes,
                     std::size_t position) {
    const std::uint32_t raw = get_u32(bytes, position);
    if (raw <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())) {
        return static_cast<std::int32_t>(raw);
    }
    const std::int64_t signed_value = static_cast<std::int64_t>(raw) - 4294967296LL;
    return static_cast<std::int32_t>(signed_value);
}

bool valid_utf8(const std::string& text) {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto first = static_cast<unsigned char>(text[i]);
        if (first <= 0x7FU) {
            ++i;
            continue;
        }
        std::size_t count = 0;
        std::uint32_t value = 0;
        if ((first & 0xE0U) == 0xC0U) {
            count = 2;
            value = first & 0x1FU;
        } else if ((first & 0xF0U) == 0xE0U) {
            count = 3;
            value = first & 0x0FU;
        } else if ((first & 0xF8U) == 0xF0U) {
            count = 4;
            value = first & 0x07U;
        } else {
            return false;
        }
        if (i + count > text.size()) {
            return false;
        }
        for (std::size_t j = 1; j < count; ++j) {
            const auto next = static_cast<unsigned char>(text[i + j]);
            if ((next & 0xC0U) != 0x80U) {
                return false;
            }
            value = (value << 6U) | (next & 0x3FU);
        }
        if ((count == 2 && value < 0x80U) ||
            (count == 3 && value < 0x800U) ||
            (count == 4 && value < 0x10000U) ||
            value > 0x10FFFFU || (value >= 0xD800U && value <= 0xDFFFU)) {
            return false;
        }
        i += count;
    }
    return true;
}

std::vector<std::uint8_t> make_record_payload(const label_t& label,
                                               const value_t& value) {
    if (label.size() > std::numeric_limits<std::uint32_t>::max() ||
        value.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw error("label or vector is too large");
    }
    if (!valid_utf8(label)) {
        throw error("label must be valid UTF-8");
    }
    const std::uint64_t fixed_size = 9ULL + label.size();
    if (fixed_size > kMaxPayload ||
        value.size() > (kMaxPayload - fixed_size) / sizeof(std::int32_t)) {
        throw error("record payload is too large");
    }
    std::vector<std::uint8_t> payload;
    payload.reserve(static_cast<std::size_t>(fixed_size) +
                    value.size() * sizeof(std::int32_t));
    payload.push_back(kRecord);
    put_u32(payload, static_cast<std::uint32_t>(label.size()));
    payload.insert(payload.end(), label.begin(), label.end());
    put_u32(payload, static_cast<std::uint32_t>(value.size()));
    for (const auto number : value) {
        put_i32(payload, number);
    }
    if (payload.size() > kMaxPayload) {
        throw error("record payload is too large");
    }
    return payload;
}

std::vector<std::uint8_t> make_erase_payload(const label_t& label) {
    if (label.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw error("label is too large");
    }
    if (!valid_utf8(label)) {
        throw error("label must be valid UTF-8");
    }
    if (5ULL + label.size() > kMaxPayload) {
        throw error("erase payload is too large");
    }
    std::vector<std::uint8_t> payload;
    payload.reserve(5 + label.size());
    payload.push_back(kErase);
    put_u32(payload, static_cast<std::uint32_t>(label.size()));
    payload.insert(payload.end(), label.begin(), label.end());
    return payload;
}

struct decoded_payload {
    std::uint8_t operation = 0;
    label_t label;
    value_t value;
};

decoded_payload decode_payload(const std::vector<std::uint8_t>& payload,
                               std::uint64_t record_offset) {
    auto fail = [record_offset](const std::string& message) -> void {
        throw corrupt_error(message, record_offset);
    };
    if (payload.size() < 5) {
        fail("payload is too short");
    }
    decoded_payload result;
    result.operation = payload[0];
    if (result.operation != kRecord && result.operation != kErase) {
        fail("unknown operation code");
    }
    const std::uint32_t label_size = get_u32(payload, 1);
    if (label_size > payload.size() - 5) {
        fail("invalid label length");
    }
    result.label.assign(reinterpret_cast<const char*>(payload.data() + 5),
                        label_size);
    if (!valid_utf8(result.label)) {
        fail("label is not valid UTF-8");
    }
    std::size_t position = 5 + label_size;
    if (result.operation == kErase) {
        if (position != payload.size()) {
            fail("erase payload has extra bytes");
        }
        return result;
    }
    if (position + 4 > payload.size()) {
        fail("record payload has no vector length");
    }
    const std::uint32_t count = get_u32(payload, position);
    position += 4;
    if (static_cast<std::uint64_t>(count) * sizeof(std::int32_t) !=
        payload.size() - position) {
        fail("invalid vector length");
    }
    result.value.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        result.value.push_back(get_i32(payload, position));
        position += 4;
    }
    return result;
}

std::vector<std::uint8_t> frame_payload(
    const std::vector<std::uint8_t>& payload) {
    if (payload.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw error("payload is too large");
    }
    std::vector<std::uint8_t> framed;
    framed.reserve(payload.size() + 16);
    put_u32(framed, static_cast<std::uint32_t>(payload.size()));
    framed.insert(framed.end(), payload.begin(), payload.end());
    put_u32(framed, crc32(payload));
    while (framed.size() % 8 != 0) {
        framed.push_back(0);
    }
    return framed;
}

void write_all(int fd, const std::uint8_t* data, std::size_t size) {
    std::size_t written = 0;
    while (written < size) {
        const ssize_t count = ::write(fd, data + written, size - written);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw_io("write failed");
        }
        if (count == 0) {
            errno = EIO;
            throw_io("write returned zero");
        }
        written += static_cast<std::size_t>(count);
    }
}

void write_file_synced(const std::filesystem::path& path,
                       const std::vector<std::uint8_t>& bytes) {
    fd_handle fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644));
    if (fd.get() < 0) {
        throw_io("cannot create file");
    }
    if (!bytes.empty()) {
        write_all(fd.get(), bytes.data(), bytes.size());
    }
    if (::fsync(fd.get()) != 0) {
        throw_io("fsync temporary file failed");
    }
}

void validate_header(const std::vector<std::uint8_t>& bytes,
                     const std::string& file_name) {
    if (bytes.size() < kHeader.size()) {
        throw corrupt_error(file_name + " header is incomplete", 0);
    }
    if (!std::equal(kHeader.begin(), kHeader.begin() + 4, bytes.begin())) {
        throw corrupt_error(file_name + " has invalid magic", 0);
    }
    const std::uint32_t version = get_u32(bytes, 4);
    if (version != 1) {
        throw unknown_version("unsupported " + file_name + " version", 4);
    }
    for (std::size_t i = 8; i < 16; ++i) {
        if (bytes[i] != 0) {
            throw corrupt_error(file_name + " reserved header bytes are not zero", i);
        }
    }
}

} // namespace

std::uint32_t crc32(const std::vector<std::uint8_t>& bytes) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::uint8_t byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            if ((crc & 1U) != 0U) {
                crc = (crc >> 1U) ^ 0xEDB88320U;
            } else {
                crc >>= 1U;
            }
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

io_error::io_error(const std::string& message, int error_code)
    : error(message), error_code_(error_code) {}

int io_error::code() const noexcept { return error_code_; }

corrupt_error::corrupt_error(const std::string& message, std::uint64_t offset)
    : error(message), offset_(offset) {}

std::uint64_t corrupt_error::offset() const noexcept { return offset_; }

unknown_version::unknown_version(const std::string& message,
                                 std::uint64_t offset)
    : corrupt_error(message, offset) {}

logger::logger(std::filesystem::path directory, config cfg)
    : directory_(std::move(directory)),
      journal_path_(directory_ / "journal.bin"),
      summary_path_(directory_ / "summary.bin"),
      config_(std::move(cfg)) {
    if (config_.fsync_every == 0) {
        throw error("fsync_every must be greater than zero");
    }
    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    if (ec) {
        throw io_error("cannot create database directory: " + ec.message(), ec.value());
    }
    initialize_files();
    recover();
}

logger::~logger() noexcept {
    if (pending_sync_ != 0 && !poisoned_) {
        try {
            sync_journal();
        } catch (...) {
        }
    }
}

void logger::initialize_files() {
    std::error_code ec;
    const bool journal_exists = std::filesystem::exists(journal_path_, ec);
    if (ec) {
        throw io_error("cannot inspect journal path: " + ec.message(), ec.value());
    }
    if (!journal_exists) {
        std::vector<std::uint8_t> header(kHeader.begin(), kHeader.end());
        write_file_synced(journal_path_, header);
        sync_directory(directory_);
        return;
    }
    const auto size = std::filesystem::file_size(journal_path_, ec);
    if (ec) {
        throw io_error("cannot inspect journal size: " + ec.message(), ec.value());
    }
    if (size == 0) {
        std::vector<std::uint8_t> header(kHeader.begin(), kHeader.end());
        write_file_synced(journal_path_, header);
        sync_directory(directory_);
    }
}

void logger::recover() {
    std::error_code ec;
    const bool summary_exists = std::filesystem::exists(summary_path_, ec);
    if (ec) {
        throw io_error("cannot inspect summary path: " + ec.message(), ec.value());
    }
    if (summary_exists) {
        recover_summary();
    }
    recover_journal();
}

void logger::recover_summary() {
    const auto bytes = read_file(summary_path_);
    validate_header(bytes, "summary.bin");
    std::size_t position = 16;
    std::optional<label_t> previous_label;
    while (position < bytes.size()) {
        const std::size_t start = position;
        if (bytes.size() - position < 4) {
            throw corrupt_error("summary has a truncated record length", start);
        }
        const std::uint32_t length = get_u32(bytes, position);
        position += 4;
        if (length > kMaxPayload || bytes.size() - position <
                                         static_cast<std::size_t>(length) + 4) {
            throw corrupt_error("summary has a truncated record", start);
        }
        std::vector<std::uint8_t> payload(bytes.begin() + static_cast<std::ptrdiff_t>(position),
                                          bytes.begin() + static_cast<std::ptrdiff_t>(position + length));
        position += length;
        const std::uint32_t expected = get_u32(bytes, position);
        position += 4;
        if (crc32(payload) != expected) {
            throw corrupt_error("summary CRC32 mismatch", start);
        }
        const auto decoded = decode_payload(payload, start);
        if (decoded.operation != kRecord) {
            throw corrupt_error("summary contains a non-record operation", start);
        }
        if (previous_label && !(*previous_label < decoded.label)) {
            throw corrupt_error("summary labels are not strictly sorted", start);
        }
        previous_label = decoded.label;
        location where{file_kind::summary, start, length};
        entries_[decoded.label] = where;
        const std::size_t used = position - start;
        const std::size_t padding = (8 - (used % 8)) % 8;
        if (bytes.size() - position < padding) {
            throw corrupt_error("summary padding is incomplete", position);
        }
        for (std::size_t i = 0; i < padding; ++i) {
            if (bytes[position + i] != 0) {
                throw corrupt_error("summary padding is not zero", position + i);
            }
        }
        position += padding;
    }
}

void logger::recover_journal() {
    const auto bytes = read_file(journal_path_);
    validate_header(bytes, "journal.bin");
    std::size_t position = 16;
    std::size_t valid_end = 16;
    while (position < bytes.size()) {
        const std::size_t start = position;
        if (bytes.size() - position < 4) {
            break; // torn tail: not enough bytes for a length
        }
        const std::uint32_t length = get_u32(bytes, position);
        if (length > kMaxPayload) {
            break; // invalid framing is treated as the beginning of a bad tail
        }
        position += 4;
        if (bytes.size() - position < static_cast<std::size_t>(length) + 4) {
            break; // torn payload or CRC at the end
        }
        std::vector<std::uint8_t> payload(bytes.begin() + static_cast<std::ptrdiff_t>(position),
                                          bytes.begin() + static_cast<std::ptrdiff_t>(position + length));
        position += length;
        const std::uint32_t expected = get_u32(bytes, position);
        position += 4;
        const std::size_t used = position - start;
        const std::size_t padding = (8 - (used % 8)) % 8;
        if (bytes.size() - position < padding) {
            break;
        }
        bool padding_ok = true;
        for (std::size_t i = 0; i < padding; ++i) {
            if (bytes[position + i] != 0) {
                padding_ok = false;
                break;
            }
        }
        if (!padding_ok || crc32(payload) != expected) {
            position = start;
            break;
        }
        decoded_payload decoded;
        try {
            decoded = decode_payload(payload, start);
        } catch (const corrupt_error&) {
            position = start;
            break;
        }
        location where{file_kind::journal, start, length};
        if (decoded.operation == kRecord) {
            entries_[decoded.label] = where;
        } else {
            entries_.erase(decoded.label);
        }
        position += padding;
        valid_end = position;
    }
    journal_end_ = valid_end;
    if (valid_end != bytes.size()) {
        repair_journal(valid_end);
    }
}

void logger::repair_journal(std::uint64_t valid_size) {
    const auto old_bytes = read_file(journal_path_);
    if (valid_size > old_bytes.size()) {
        throw corrupt_error("invalid journal repair position", valid_size);
    }
    std::vector<std::uint8_t> good(old_bytes.begin(),
                                   old_bytes.begin() + static_cast<std::ptrdiff_t>(valid_size));
    const auto temp = directory_ / "journal.repair.tmp";
    write_file_synced(temp, good);
    if (::rename(temp.c_str(), journal_path_.c_str()) != 0) {
        throw_io("rename repaired journal failed");
    }
    sync_directory(directory_);
}

void logger::ensure_healthy() const {
    if (poisoned_) {
        throw io_error("logger must be reopened after a failed journal append", EIO);
    }
}

logger::location logger::append_record(const label_t& label,
                                       const value_t& value) {
    const auto payload = make_record_payload(label, value);
    std::uint64_t start = 0;
    append_payload(payload, &start);
    return location{file_kind::journal, start, static_cast<std::uint32_t>(payload.size())};
}

void logger::append_erase(const label_t& label) {
    const auto payload = make_erase_payload(label);
    append_payload(payload, nullptr);
}

void logger::append_payload(const std::vector<std::uint8_t>& payload,
                            std::uint64_t* record_offset) {
    ensure_healthy();
    const auto framed = frame_payload(payload);
    const std::uint64_t start = journal_end_;
    fd_handle fd(::open(journal_path_.c_str(), O_WRONLY | O_APPEND));
    if (fd.get() < 0) {
        throw_io("cannot open journal for append");
    }
    bool inject_after_complete_write = false;
    try {
        if (config_.fail_after_bytes && !fault_used_) {
            const std::size_t amount = std::min(*config_.fail_after_bytes, framed.size());
            if (amount < framed.size()) {
                if (amount > 0) {
                    write_all(fd.get(), framed.data(), amount);
                }
                fault_used_ = true;
                poisoned_ = true;
                errno = EIO;
                throw_io("injected partial journal write failure");
            }
            write_all(fd.get(), framed.data(), framed.size());
            fault_used_ = true;
            inject_after_complete_write = true;
        } else {
            write_all(fd.get(), framed.data(), framed.size());
        }
    } catch (...) {
        poisoned_ = true;
        throw;
    }
    journal_end_ += framed.size();
    if (record_offset != nullptr) {
        *record_offset = start;
    }
    ++pending_sync_;
    if (pending_sync_ >= config_.fsync_every) {
        try {
            sync_journal();
        } catch (...) {
            poisoned_ = true;
            throw;
        }
    }
    if (inject_after_complete_write) {
        poisoned_ = true;
        errno = EIO;
        throw_io("injected stop after complete journal write");
    }
}

void logger::sync_journal() {
    ensure_healthy();
    sync_path(journal_path_);
    pending_sync_ = 0;
}

std::optional<value_t> logger::record(label_t label, value_t value) {
    ensure_healthy();
    const auto old_value = read_live(label);
    const location where = append_record(label, value);
    entries_[label] = where;
    remove_from_cache(label);
    cache_value(label, std::move(value));
    maybe_auto_compact();
    return old_value;
}

std::optional<value_t> logger::read_live(const label_t& label) const {
    const auto found = entries_.find(label);
    if (found == entries_.end()) {
        return std::nullopt;
    }
    const auto cached = cache_.find(label);
    if (cached != cache_.end()) {
        touch_cache(label);
        return cached->second.value;
    }
    value_t value = load_value(label, found->second);
    cache_value(label, value);
    return value;
}

std::optional<value_t> logger::read(const label_t& label) const {
    return read_live(label);
}

std::optional<value_t> logger::erase(const label_t& label) {
    ensure_healthy();
    const auto old_value = read_live(label);
    if (!old_value) {
        return std::nullopt;
    }
    append_erase(label);
    entries_.erase(label);
    remove_from_cache(label);
    maybe_auto_compact();
    return old_value;
}

std::size_t logger::size() const noexcept { return entries_.size(); }

std::size_t logger::journal_size() const {
    std::error_code ec;
    const auto size = std::filesystem::file_size(journal_path_, ec);
    if (ec) {
        throw io_error("cannot get journal size: " + ec.message(), ec.value());
    }
    return static_cast<std::size_t>(size);
}

void logger::touch_cache(const label_t& label) const {
    const auto found = cache_.find(label);
    if (found == cache_.end()) {
        return;
    }
    lru_.erase(found->second.position);
    lru_.push_front(label);
    found->second.position = lru_.begin();
}

void logger::remove_from_cache(const label_t& label) const {
    const auto found = cache_.find(label);
    if (found == cache_.end()) {
        return;
    }
    cache_bytes_ -= found->second.bytes;
    lru_.erase(found->second.position);
    cache_.erase(found);
}

std::size_t logger::cache_bytes_for(const label_t& label,
                                   const value_t& value) const {
    return label.size() + value.size() * sizeof(std::int32_t);
}

void logger::cache_value(const label_t& label, value_t value) const {
    remove_from_cache(label);
    const std::size_t bytes = cache_bytes_for(label, value);
    if (bytes > config_.ram_limit) {
        return;
    }
    while (!lru_.empty() && cache_bytes_ > config_.ram_limit - bytes) {
        const label_t victim = lru_.back();
        remove_from_cache(victim);
    }
    lru_.push_front(label);
    cache_.emplace(label, cache_entry{std::move(value), lru_.begin(), bytes});
    cache_bytes_ += bytes;
}

bool logger::is_live(const label_t& label) const {
    return entries_.find(label) != entries_.end();
}

value_t logger::load_value(const label_t& label, const location& where) const {
    const auto path = where.file == file_kind::journal ? journal_path_ : summary_path_;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw io_error("cannot open value file: " + path.string(), errno);
    }
    input.seekg(static_cast<std::streamoff>(where.record_offset), std::ios::beg);
    std::array<std::uint8_t, 4> length_bytes{};
    input.read(reinterpret_cast<char*>(length_bytes.data()), 4);
    if (!input) {
        throw corrupt_error("cannot read stored record length", where.record_offset);
    }
    const std::vector<std::uint8_t> length_vector(length_bytes.begin(), length_bytes.end());
    const std::uint32_t length = get_u32(length_vector, 0);
    if (length != where.payload_size || length > kMaxPayload) {
        throw corrupt_error("stored record length changed", where.record_offset);
    }
    std::vector<std::uint8_t> payload(length);
    if (!payload.empty()) {
        input.read(reinterpret_cast<char*>(payload.data()), length);
    }
    std::array<std::uint8_t, 4> crc_bytes{};
    input.read(reinterpret_cast<char*>(crc_bytes.data()), 4);
    if (!input) {
        throw corrupt_error("stored record is incomplete", where.record_offset);
    }
    const std::vector<std::uint8_t> crc_vector(crc_bytes.begin(), crc_bytes.end());
    if (crc32(payload) != get_u32(crc_vector, 0)) {
        throw corrupt_error("stored record CRC32 mismatch", where.record_offset);
    }
    const auto decoded = decode_payload(payload, where.record_offset);
    if (decoded.operation != kRecord || decoded.label != label) {
        throw corrupt_error("stored record does not match index", where.record_offset);
    }
    return decoded.value;
}

logger::iterator logger::begin() const {
    std::vector<label_t> keys;
    keys.reserve(entries_.size());
    for (const auto& entry : entries_) {
        keys.push_back(entry.first);
    }
    return iterator(this, std::move(keys), 0);
}

logger::iterator logger::end() const { return iterator(this, true); }

std::vector<logger::item_type> logger::range(const label_t& from,
                                              const label_t& to) const {
    std::vector<item_type> result;
    if (!(from < to)) {
        return result;
    }
    for (auto it = entries_.lower_bound(from); it != entries_.end() && it->first < to; ++it) {
        auto value = read_live(it->first);
        if (value) {
            result.emplace_back(it->first, std::move(*value));
        }
    }
    return result;
}

void logger::summary() {
    ensure_healthy();
    if (pending_sync_ != 0) {
        sync_journal();
    }

    std::vector<std::uint8_t> bytes(kHeader.begin(), kHeader.end());
    std::map<label_t, location> new_locations;
    for (const auto& [label, old_location] : entries_) {
        const value_t value = load_value(label, old_location);
        const auto payload = make_record_payload(label, value);
        const auto framed = frame_payload(payload);
        if (framed.size() > kMaxFileSize - bytes.size()) {
            throw error("summary file exceeds the 256 MiB implementation limit");
        }
        const std::uint64_t start = bytes.size();
        bytes.insert(bytes.end(), framed.begin(), framed.end());
        new_locations[label] = location{file_kind::summary, start,
                                        static_cast<std::uint32_t>(payload.size())};
    }

    const auto temp = directory_ / "summary.tmp";
    write_file_synced(temp, bytes);
    if (::rename(temp.c_str(), summary_path_.c_str()) != 0) {
        throw_io("rename summary failed");
    }
    sync_directory(directory_);

    entries_ = std::move(new_locations);
    for (const auto& key : std::vector<label_t>(lru_.begin(), lru_.end())) {
        remove_from_cache(key);
    }

    std::vector<std::uint8_t> header(kHeader.begin(), kHeader.end());
    const auto journal_temp = directory_ / "journal.tmp";
    write_file_synced(journal_temp, header);
    if (::rename(journal_temp.c_str(), journal_path_.c_str()) != 0) {
        throw_io("replace compacted journal failed");
    }
    journal_end_ = 16;
    pending_sync_ = 0;
    try {
        sync_directory(directory_);
    } catch (...) {
        poisoned_ = true;
        throw;
    }
}

void logger::compact() { summary(); }

std::vector<label_t> logger::cache_order_for_tests() const {
    return std::vector<label_t>(lru_.begin(), lru_.end());
}

void logger::maybe_auto_compact() {
    if (journal_end_ >= kAutoCompactBytes) {
        summary();
    }
}

logger::iterator::iterator(const logger* owner, std::vector<label_t> keys,
                           std::size_t index)
    : owner_(owner), keys_(std::move(keys)), index_(index), at_end_(false) {
    skip_removed();
}

logger::iterator::iterator(const logger* owner, bool at_end)
    : owner_(owner), at_end_(at_end) {}

void logger::iterator::skip_removed() {
    while (!at_end_ && owner_ != nullptr && index_ < keys_.size() &&
           !owner_->is_live(keys_[index_])) {
        ++index_;
    }
    if (!at_end_ && index_ >= keys_.size()) {
        at_end_ = true;
    }
}

logger::iterator::value_type logger::iterator::operator*() const {
    if (at_end_ || owner_ == nullptr || index_ >= keys_.size()) {
        throw error("cannot dereference end iterator");
    }
    const auto value = owner_->read(keys_[index_]);
    if (!value) {
        throw error("iterator element was erased");
    }
    return {keys_[index_], *value};
}

logger::iterator& logger::iterator::operator++() {
    if (!at_end_) {
        ++index_;
        skip_removed();
    }
    return *this;
}

logger::iterator logger::iterator::operator++(int) {
    iterator copy = *this;
    ++(*this);
    return copy;
}

bool logger::iterator::operator==(const iterator& other) const {
    if (owner_ != other.owner_) {
        return false;
    }
    if (at_end_ || other.at_end_) {
        return at_end_ == other.at_end_;
    }
    return index_ == other.index_ && keys_ == other.keys_;
}

bool logger::iterator::operator!=(const iterator& other) const {
    return !(*this == other);
}

} // namespace lablog
