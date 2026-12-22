#include "wavebench/wavebench.hpp"

#include <algorithm>
#include <barrier>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <latch>
#include <sstream>
#include <thread>

namespace wavebench {
namespace {

constexpr double kCflLimit = 0.70710678118654752440;
constexpr std::uint32_t kSnapshotVersion = 1;
constexpr std::size_t kSnapshotPeriod = 24;

void write_u32(std::ostream& out, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        out.put(static_cast<char>((value >> shift) & 0xFFU));
    }
    if (!out) {
        throw error("cannot write snapshot");
    }
}

std::uint32_t read_u32(std::istream& in) {
    std::uint32_t value = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        const int byte = in.get();
        if (byte == std::char_traits<char>::eof()) {
            throw error("truncated snapshot");
        }
        value |= static_cast<std::uint32_t>(static_cast<unsigned char>(byte)) << shift;
    }
    return value;
}

[[maybe_unused]] void write_double(std::ostream& out, double value) {
    const std::uint64_t bits = std::bit_cast<std::uint64_t>(value);
    for (unsigned shift = 0; shift < 64; shift += 8) {
        out.put(static_cast<char>((bits >> shift) & 0xFFU));
    }
    if (!out) {
        throw error("cannot write snapshot values");
    }
}

[[maybe_unused]] double read_double(std::istream& in) {
    std::uint64_t bits = 0;
    for (unsigned shift = 0; shift < 64; shift += 8) {
        const int byte = in.get();
        if (byte == std::char_traits<char>::eof()) {
            throw error("truncated snapshot values");
        }
        bits |= static_cast<std::uint64_t>(static_cast<unsigned char>(byte)) << shift;
    }
    return std::bit_cast<double>(bits);
}

std::string make_fault_message(std::size_t region,
                               std::size_t step,
                               std::size_t i,
                               std::size_t j,
                               double value) {
    std::ostringstream message;
    message << "non-finite value in region " << region << ", step " << step
            << ", node (" << i << ", " << j << "): " << value;
    return message.str();
}

} // namespace

numerics_error::numerics_error(const std::string& message,
                               std::size_t region,
                               std::size_t step,
                               std::size_t i,
                               std::size_t j)
    : error(message), region_(region), step_(step), i_(i), j_(j) {}

bench::bench(config cfg) : cfg_(std::move(cfg)) {
    validate_config();

    if (cfg_.worker_count == 0) {
        const unsigned int reported = std::thread::hardware_concurrency();
        worker_count_ = std::clamp<std::size_t>(reported == 0 ? 2 : reported, 2, 16);
    } else {
        worker_count_ = cfg_.worker_count;
    }

    build_regions();
    region_faults_.resize(regions_.size());

    const std::size_t count = cfg_.grid_w * cfg_.grid_h;
    previous_.resize(count);
    current_.resize(count);
    next_.assign(count, 0.0);

    const field_fn& prev_fn = cfg_.initial_prev ? cfg_.initial_prev : cfg_.initial;
    for (std::size_t j = 0; j < cfg_.grid_h; ++j) {
        for (std::size_t i = 0; i < cfg_.grid_w; ++i) {
            double x_denominator = static_cast<double>(cfg_.grid_w - 1);
            double y_denominator = static_cast<double>(cfg_.grid_h - 1);
            if (cfg_.boundary == boundary_condition::periodic) {
                x_denominator = static_cast<double>(cfg_.grid_w);
                y_denominator = static_cast<double>(cfg_.grid_h);
            }
            const double x = static_cast<double>(i) / x_denominator;
            const double y = static_cast<double>(j) / y_denominator;

            double now = cfg_.initial(x, y);
            double before = prev_fn(x, y);
            if (!std::isfinite(now) || !std::isfinite(before)) {
                throw config_error("initial profile contains NaN or infinity");
            }

            if (cfg_.boundary == boundary_condition::clamped &&
                (i == 0 || j == 0 || i + 1 == cfg_.grid_w || j + 1 == cfg_.grid_h)) {
                now = 0.0;
                before = 0.0;
            }

            current_[index(i, j)] = now;
            previous_[index(i, j)] = before;
        }
    }
}

void bench::validate_config() const {
    if (cfg_.grid_w < 3 || cfg_.grid_h < 3) {
        throw config_error("grid dimensions must be at least 3 by 3");
    }
    if (cfg_.grid_w > std::numeric_limits<std::uint32_t>::max() ||
        cfg_.grid_h > std::numeric_limits<std::uint32_t>::max()) {
        throw config_error("grid dimensions do not fit snapshot format");
    }
    if (cfg_.grid_w > std::numeric_limits<std::size_t>::max() / cfg_.grid_h) {
        throw config_error("grid size overflows size_t");
    }
    if (!std::isfinite(cfg_.rho) || cfg_.rho <= 0.0 || cfg_.rho > kCflLimit) {
        throw config_error("rho must be in (0, 1/sqrt(2)]");
    }
    if (!std::isfinite(cfg_.gamma) || cfg_.gamma < 0.0) {
        throw config_error("gamma must be finite and non-negative");
    }
    if (!cfg_.initial) {
        throw config_error("initial profile is required");
    }
    if (!std::isfinite(cfg_.epsilon_amp) || cfg_.epsilon_amp < 0.0) {
        throw config_error("epsilon_amp must be finite and non-negative");
    }
    if (cfg_.region_count == 0) {
        throw config_error("region_count must be at least one");
    }
    if (cfg_.region_count > std::numeric_limits<std::size_t>::max() / cfg_.grid_h) {
        throw config_error("region_count is too large");
    }
    if (cfg_.worker_count > static_cast<std::size_t>(std::barrier<>::max() - 1)) {
        throw config_error("worker_count is too large for the barrier");
    }
}

void bench::build_regions() {
    regions_.reserve(cfg_.region_count);
    for (std::size_t region = 0; region < cfg_.region_count; ++region) {
        const std::size_t first = region * cfg_.grid_h / cfg_.region_count;
        const std::size_t last = (region + 1) * cfg_.grid_h / cfg_.region_count;
        regions_.push_back({first, last});
    }
}

std::size_t bench::index(std::size_t i, std::size_t j) const noexcept {
    return j * cfg_.grid_w + i;
}

void bench::atomic_max(std::atomic<double>& target, double value) noexcept {
    double old = target.load(std::memory_order_relaxed);
    while (old < value &&
           !target.compare_exchange_weak(old, value,
                                         std::memory_order_relaxed,
                                         std::memory_order_relaxed)) {
    }
}

double bench::sample(const std::vector<double>& values,
                     std::ptrdiff_t i,
                     std::ptrdiff_t j) const {
    const auto width = static_cast<std::ptrdiff_t>(cfg_.grid_w);
    const auto height = static_cast<std::ptrdiff_t>(cfg_.grid_h);

    if (cfg_.boundary == boundary_condition::periodic) {
        i = (i + width) % width;
        j = (j + height) % height;
    } else if (cfg_.boundary == boundary_condition::reflecting) {
        if (i < 0) i = 1;
        if (j < 0) j = 1;
        if (i >= width) i = width - 2;
        if (j >= height) j = height - 2;
    }

    return values[index(static_cast<std::size_t>(i), static_cast<std::size_t>(j))];
}

void bench::compute_region(std::size_t region, std::size_t step) {
    fault_info fault;
    fault.region = region;
    double local_max = 0.0;

    const region_range range = regions_[region];
    std::size_t first_row = range.first_row;
    std::size_t last_row = range.last_row;
    std::size_t first_col = 0;
    std::size_t last_col = cfg_.grid_w;

    if (cfg_.boundary == boundary_condition::clamped) {
        first_row = std::max<std::size_t>(first_row, 1);
        last_row = std::min<std::size_t>(last_row, cfg_.grid_h - 1);
        first_col = 1;
        last_col = cfg_.grid_w - 1;
    }

    bool injected = false;
    for (std::size_t j = first_row; j < last_row; ++j) {
        for (std::size_t i = first_col; i < last_col; ++i) {
            const std::size_t at = index(i, j);
            const double center = current_[at];
            double laplacian = 0.0;
            if (cfg_.boundary == boundary_condition::clamped) {
                laplacian = current_[at + 1] + current_[at - 1] +
                            current_[at + cfg_.grid_w] + current_[at - cfg_.grid_w] -
                            4.0 * center;
            } else {
                laplacian =
                    sample(current_, static_cast<std::ptrdiff_t>(i) + 1, static_cast<std::ptrdiff_t>(j)) +
                    sample(current_, static_cast<std::ptrdiff_t>(i) - 1, static_cast<std::ptrdiff_t>(j)) +
                    sample(current_, static_cast<std::ptrdiff_t>(i), static_cast<std::ptrdiff_t>(j) + 1) +
                    sample(current_, static_cast<std::ptrdiff_t>(i), static_cast<std::ptrdiff_t>(j) - 1) -
                    4.0 * center;
            }

            double value = 2.0 * center - previous_[at]
                         + cfg_.rho * cfg_.rho * laplacian
                         - cfg_.gamma * cfg_.rho * (center - previous_[at]);

            if (!injected && cfg_.test_nan_step == step && cfg_.test_nan_region == region) {
                value = std::numeric_limits<double>::quiet_NaN();
                injected = true;
            }

            next_[at] = value;
            if (!std::isfinite(value)) {
                if (!fault.found) {
                    fault.found = true;
                    fault.i = i;
                    fault.j = j;
                    fault.value = value;
                }
            } else {
                local_max = std::max(local_max, std::abs(value));
            }
        }
    }

    region_faults_[region] = fault;
    atomic_max(max_amplitude_, local_max);
}

void bench::worker_loop(std::size_t worker_id, std::barrier<>& sync) {
    std::size_t step = steps_done_.load(std::memory_order_relaxed) + 1;
    while (true) {
        for (std::size_t region = worker_id; region < regions_.size(); region += worker_count_) {
            compute_region(region, step);
        }

        sync.arrive_and_wait();
        sync.arrive_and_wait();
        if (!continue_run_) {
            return;
        }
        ++step;
    }
}

double bench::calculate_energy() const {
    double energy = 0.0;
    const double velocity_denominator = 2.0 * cfg_.rho;

    // For the clamped variant, the sum is over interior nodes.
    for (std::size_t j = 1; j + 1 < cfg_.grid_h; ++j) {
        for (std::size_t i = 1; i + 1 < cfg_.grid_w; ++i) {
            const std::size_t at = index(i, j);
            const double velocity = (next_[at] - previous_[at]) / velocity_denominator;
            const double dx = current_[index(i + 1, j)] - current_[index(i - 1, j)];
            const double dy = current_[index(i, j + 1)] - current_[index(i, j - 1)];
            energy += 0.5 * velocity * velocity + 0.125 * (dx * dx + dy * dy);
        }
    }
    return energy;
}

void bench::run(std::size_t max_steps) {
    bool expected = false;
    if (!run_active_.compare_exchange_strong(expected, true)) {
        throw error("run() is already active");
    }
    struct active_guard {
        std::atomic<bool>& active;
        ~active_guard() { active.store(false, std::memory_order_release); }
    } guard{run_active_};

    stop_requested_.store(false, std::memory_order_release);
    if (max_steps == 0) {
        return;
    }

    std::barrier sync(static_cast<std::ptrdiff_t>(worker_count_ + 1));
    std::latch start_gate(1);
    std::atomic<bool> launch_ok{true};
    std::vector<std::thread> workers;
    workers.reserve(worker_count_);
    struct thread_joiner {
        std::vector<std::thread>& threads;
        void join_all() {
            for (std::thread& worker : threads) {
                if (worker.joinable()) worker.join();
            }
        }
        ~thread_joiner() { join_all(); }
    } join_guard{workers};

    try {
        for (std::size_t id = 0; id < worker_count_; ++id) {
            workers.emplace_back([this, id, &sync, &start_gate, &launch_ok]() {
                start_gate.wait();
                if (launch_ok.load(std::memory_order_acquire)) {
                    worker_loop(id, sync);
                }
            });
        }
    } catch (...) {
        launch_ok.store(false, std::memory_order_release);
        start_gate.count_down();
        join_guard.join_all();
        throw;
    }
    start_gate.count_down();

    std::exception_ptr main_error;
    std::size_t completed_in_call = 0;
    bool keep_running = true;

    while (completed_in_call < max_steps && keep_running) {
        sync.arrive_and_wait();

        try {
            for (const fault_info& fault : region_faults_) {
                if (fault.found) {
                    throw numerics_error(
                        make_fault_message(fault.region, steps_done_.load() + 1,
                                           fault.i, fault.j, fault.value),
                        fault.region, steps_done_.load() + 1, fault.i, fault.j);
                }
            }

            if (cfg_.collect_energy) {
                energy_profile_.push_back(calculate_energy());
            }
            previous_.swap(current_);
            current_.swap(next_);
            const std::size_t completed_step = steps_done_.fetch_add(1) + 1;
            ++completed_in_call;

            if (completed_step % kSnapshotPeriod == 0) {
                std::ostringstream name;
                name << "frame_" << std::setw(4) << std::setfill('0') << completed_step << ".bin";
                write_snapshot_file(cfg_.snapshot_directory / name.str());
            }

            if (cfg_.test_after_step) {
                cfg_.test_after_step(completed_step);
            }

            const bool amplitude_is_small =
                cfg_.epsilon_amp > 0.0 &&
                max_amplitude_.load(std::memory_order_relaxed) < cfg_.epsilon_amp;
            keep_running = completed_in_call < max_steps &&
                           !stop_requested_.load(std::memory_order_acquire) &&
                           !amplitude_is_small;
        } catch (...) {
            main_error = std::current_exception();
            keep_running = false;
        }

        continue_run_ = keep_running;
        max_amplitude_.store(0.0, std::memory_order_relaxed);
        sync.arrive_and_wait();
    }

    join_guard.join_all();

    if (main_error) {
        std::rethrow_exception(main_error);
    }
}

void bench::stop() noexcept {
    stop_requested_.store(true, std::memory_order_release);
}

void bench::ensure_inactive(const char* operation) const {
    if (run_active_.load(std::memory_order_acquire)) {
        throw error(std::string(operation) + " is not available during run()");
    }
}

const std::vector<double>& bench::field() const {
    ensure_inactive("field()");
    return current_;
}

std::size_t bench::steps_done() const noexcept {
    return steps_done_.load(std::memory_order_acquire);
}

bench::metrics bench::stats() const {
    ensure_inactive("stats()");
    metrics result;
    result.steps = steps_done();
    result.threads = worker_count_;
    result.energy_profile = energy_profile_;
    return result;
}

void bench::snapshot(const std::filesystem::path& file) const {
    ensure_inactive("snapshot()");
    write_snapshot_file(file);
}

void bench::write_snapshot_file(const std::filesystem::path& file) const {
    static_assert(std::numeric_limits<double>::is_iec559,
                  "snapshot format requires IEEE-754 double");
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw error("cannot open snapshot for writing: " + file.string());
    }

    out.write("WBCH", 4);
    if (!out) throw error("cannot write snapshot magic");
    write_u32(out, kSnapshotVersion);
    write_u32(out, static_cast<std::uint32_t>(cfg_.grid_w));
    write_u32(out, static_cast<std::uint32_t>(cfg_.grid_h));
    write_u32(out, static_cast<std::uint32_t>(steps_done()));
    if constexpr (std::endian::native == std::endian::little) {
        out.write(reinterpret_cast<const char*>(current_.data()),
                  static_cast<std::streamsize>(current_.size() * sizeof(double)));
    } else {
        for (double value : current_) {
            write_double(out, value);
        }
    }
    out.flush();
    if (!out) {
        throw error("cannot finish snapshot: " + file.string());
    }
}

snapshot_data bench::read_snapshot(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        throw error("cannot open snapshot: " + file.string());
    }

    char magic[4]{};
    in.read(magic, 4);
    if (!in || std::string(magic, 4) != "WBCH") {
        throw error("invalid snapshot magic");
    }

    const std::uint32_t version = read_u32(in);
    if (version != kSnapshotVersion) {
        throw error("unknown snapshot version");
    }

    snapshot_data result;
    result.width = read_u32(in);
    result.height = read_u32(in);
    result.step = read_u32(in);
    if (result.width < 3 || result.height < 3 ||
        result.width > std::numeric_limits<std::size_t>::max() / result.height) {
        throw error("invalid snapshot dimensions");
    }

    const std::size_t count = result.width * result.height;
    result.field.resize(count);
    if constexpr (std::endian::native == std::endian::little) {
        in.read(reinterpret_cast<char*>(result.field.data()),
                static_cast<std::streamsize>(count * sizeof(double)));
        if (!in) {
            throw error("truncated snapshot values");
        }
    } else {
        for (double& value : result.field) {
            value = read_double(in);
        }
    }

    if (in.peek() != std::char_traits<char>::eof()) {
        throw error("snapshot contains trailing data");
    }
    return result;
}

} // namespace wavebench
