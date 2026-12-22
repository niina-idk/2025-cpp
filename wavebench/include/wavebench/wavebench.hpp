#pragma once

#include <atomic>
#include <barrier>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace wavebench {

class error : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class config_error : public error {
public:
    using error::error;
};

class numerics_error : public error {
public:
    numerics_error(const std::string& message,
                   std::size_t region,
                   std::size_t step,
                   std::size_t i,
                   std::size_t j);

    std::size_t region() const noexcept { return region_; }
    std::size_t step() const noexcept { return step_; }
    std::size_t i() const noexcept { return i_; }
    std::size_t j() const noexcept { return j_; }

private:
    std::size_t region_;
    std::size_t step_;
    std::size_t i_;
    std::size_t j_;
};

using field_fn = std::function<double(double, double)>;

enum class boundary_condition {
    clamped,
    reflecting,
    periodic
};

struct config {
    std::size_t grid_w = 256;
    std::size_t grid_h = 256;
    double rho = 0.5;
    double gamma = 0.05;
    field_fn initial;
    field_fn initial_prev;

    // Zero selects clamp(hardware_concurrency(), 2, 16).
    std::size_t worker_count = 0;
    std::size_t region_count = 4;
    double epsilon_amp = 1.0e-8;
    bool collect_energy = false;
    std::filesystem::path snapshot_directory = ".";
    boundary_condition boundary = boundary_condition::clamped;

    // Deterministic test hooks. Leave disabled in normal use.
    std::size_t test_nan_step = 0;
    std::size_t test_nan_region = static_cast<std::size_t>(-1);
    std::function<void(std::size_t)> test_after_step;
};

struct snapshot_data {
    std::size_t width = 0;
    std::size_t height = 0;
    std::size_t step = 0;
    std::vector<double> field;
};

class bench {
public:
    struct metrics {
        std::size_t steps = 0;
        std::size_t threads = 0;
        std::vector<double> energy_profile;
    };

    explicit bench(config cfg);
    ~bench() = default;

    bench(const bench&) = delete;
    bench& operator=(const bench&) = delete;

    void run(std::size_t max_steps);
    void stop() noexcept;

    void snapshot(const std::filesystem::path& file) const;
    const std::vector<double>& field() const;
    std::size_t steps_done() const noexcept;
    metrics stats() const;

    static snapshot_data read_snapshot(const std::filesystem::path& file);

private:
    struct region_range {
        std::size_t first_row;
        std::size_t last_row;
    };

    struct fault_info {
        bool found = false;
        std::size_t region = 0;
        std::size_t i = 0;
        std::size_t j = 0;
        double value = 0.0;
    };

    void validate_config() const;
    void build_regions();
    void worker_loop(std::size_t worker_id, std::barrier<>& sync);
    void compute_region(std::size_t region, std::size_t step);
    double sample(const std::vector<double>& values,
                  std::ptrdiff_t i,
                  std::ptrdiff_t j) const;
    double calculate_energy() const;
    void write_snapshot_file(const std::filesystem::path& file) const;
    void ensure_inactive(const char* operation) const;

    std::size_t index(std::size_t i, std::size_t j) const noexcept;
    static void atomic_max(std::atomic<double>& target, double value) noexcept;

    config cfg_;
    std::size_t worker_count_ = 1;
    std::vector<region_range> regions_;
    std::vector<fault_info> region_faults_;

    std::vector<double> previous_;
    std::vector<double> current_;
    std::vector<double> next_;
    std::vector<double> energy_profile_;

    std::atomic<std::size_t> steps_done_{0};
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> run_active_{false};
    std::atomic<double> max_amplitude_{0.0};
    bool continue_run_ = true;
};

} // namespace wavebench
