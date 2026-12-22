#include "wavebench/wavebench.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <latch>
#include <limits>
#include <utility>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using wavebench::bench;
using wavebench::boundary_condition;
using wavebench::config;
using wavebench::error;
using wavebench::field_fn;
using wavebench::snapshot_data;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

bool same_bits(double a, double b) {
    std::uint64_t left = 0;
    std::uint64_t right = 0;
    std::memcpy(&left, &a, sizeof(double));
    std::memcpy(&right, &b, sizeof(double));
    return left == right;
}

void require_same_field(const std::vector<double>& left,
                        const std::vector<double>& right,
                        const std::string& message) {
    require(left.size() == right.size(), message + ": different sizes");
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (!same_bits(left[i], right[i])) {
            throw std::runtime_error(message + ": different value at index " + std::to_string(i));
        }
    }
}

std::filesystem::path temporary_directory(const std::string& name) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("wavebench_" + name + "_" +
                       std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())));
    std::filesystem::remove_all(path);
    std::filesystem::create_directories(path);
    return path;
}

field_fn sine_profile() {
    return [](double x, double y) {
        return 0.1 * std::sin(3.0 * 3.14159265358979323846 * x) *
               std::sin(2.0 * 3.14159265358979323846 * y);
    };
}

config base_config(std::size_t width = 32,
                   std::size_t height = 24,
                   std::size_t workers = 1,
                   std::size_t regions = 1) {
    config cfg;
    cfg.grid_w = width;
    cfg.grid_h = height;
    cfg.rho = 0.5;
    cfg.gamma = 0.05;
    cfg.initial = sine_profile();
    cfg.worker_count = workers;
    cfg.region_count = regions;
    cfg.epsilon_amp = 0.0;
    cfg.snapshot_directory = temporary_directory("frames");
    return cfg;
}

std::vector<double> serial_reference(config cfg, std::size_t steps) {
    const std::size_t w = cfg.grid_w;
    const std::size_t h = cfg.grid_h;
    const auto at = [w](std::size_t i, std::size_t j) { return j * w + i; };
    const field_fn& prev_fn = cfg.initial_prev ? cfg.initial_prev : cfg.initial;

    std::vector<double> previous(w * h, 0.0);
    std::vector<double> current(w * h, 0.0);
    std::vector<double> next(w * h, 0.0);
    for (std::size_t j = 0; j < h; ++j) {
        for (std::size_t i = 0; i < w; ++i) {
            const double x = static_cast<double>(i) / static_cast<double>(w - 1);
            const double y = static_cast<double>(j) / static_cast<double>(h - 1);
            double a = cfg.initial(x, y);
            double b = prev_fn(x, y);
            if (i == 0 || j == 0 || i + 1 == w || j + 1 == h) {
                a = 0.0;
                b = 0.0;
            }
            current[at(i, j)] = a;
            previous[at(i, j)] = b;
        }
    }

    for (std::size_t step = 0; step < steps; ++step) {
        std::fill(next.begin(), next.end(), 0.0);
        for (std::size_t j = 1; j + 1 < h; ++j) {
            for (std::size_t i = 1; i + 1 < w; ++i) {
                const std::size_t p = at(i, j);
                const double center = current[p];
                const double laplacian = current[at(i + 1, j)] + current[at(i - 1, j)] +
                                         current[at(i, j + 1)] + current[at(i, j - 1)] -
                                         4.0 * center;
                next[p] = 2.0 * center - previous[p] +
                          cfg.rho * cfg.rho * laplacian -
                          cfg.gamma * cfg.rho * (center - previous[p]);
            }
        }
        previous.swap(current);
        current.swap(next);
    }
    return current;
}

void test_01_configuration_errors() {
    config cfg = base_config();
    cfg.rho = 0.8;
    bool caught = false;
    try { bench b(cfg); } catch (const wavebench::config_error&) { caught = true; }
    require(caught, "rho above CFL must be rejected");

    cfg = base_config(2, 10);
    caught = false;
    try { bench b(cfg); } catch (const wavebench::config_error&) { caught = true; }
    require(caught, "too-small grid must be rejected");

    cfg = base_config();
    cfg.initial = {};
    caught = false;
    try { bench b(cfg); } catch (const wavebench::config_error&) { caught = true; }
    require(caught, "missing initial profile must be rejected");
}

void test_02_cfl_boundary_is_valid() {
    config cfg = base_config();
    cfg.rho = 1.0 / std::sqrt(2.0);
    bench b(cfg);
    b.run(2);
    require(b.steps_done() == 2, "CFL boundary should be accepted");
}

void test_03_serial_oracle_16_by_12_50_steps() {
    config cfg = base_config(16, 12, 1, 1);
    const auto expected = serial_reference(cfg, 50);
    bench b(cfg);
    b.run(50);
    require_same_field(b.field(), expected, "single-worker solver differs from test oracle");
}

void test_04_parallel_bitwise_match_256_by_256() {
    config reference_cfg = base_config(256, 256, 1, 1);
    const auto expected = serial_reference(reference_cfg, 200);
    for (std::size_t workers : {2U, 4U, 8U}) {
        config cfg = base_config(256, 256, workers, 7);
        bench b(cfg);
        b.run(200);
        require_same_field(b.field(), expected, "parallel solver is not bit-for-bit equal");
    }
}

void test_05_boundary_conditions() {
    config clamped = base_config(20, 16, 3, 5);
    clamped.initial = [](double, double) { return 1.0; };
    bench fixed(clamped);
    fixed.run(8);
    const auto& fixed_field = fixed.field();
    for (std::size_t j = 0; j < clamped.grid_h; ++j) {
        require(fixed_field[j * clamped.grid_w] == 0.0, "left clamped edge changed");
        require(fixed_field[j * clamped.grid_w + clamped.grid_w - 1] == 0.0,
                "right clamped edge changed");
    }
    for (std::size_t i = 0; i < clamped.grid_w; ++i) {
        require(fixed_field[i] == 0.0, "top clamped edge changed");
        require(fixed_field[(clamped.grid_h - 1) * clamped.grid_w + i] == 0.0,
                "bottom clamped edge changed");
    }

    config reflecting = base_config(25, 25, 4, 6);
    reflecting.boundary = boundary_condition::reflecting;
    reflecting.initial = [](double x, double y) {
        const double dx = x - 0.5;
        const double dy = y - 0.5;
        return std::exp(-80.0 * (dx * dx + dy * dy));
    };
    bench mirror(reflecting);
    mirror.run(40);
    const auto& mirror_field = mirror.field();
    for (std::size_t j = 0; j < 25; ++j) {
        for (std::size_t i = 0; i < 25; ++i) {
            require(std::abs(mirror_field[j * 25 + i] - mirror_field[j * 25 + (24 - i)]) < 1e-14,
                    "reflecting solution lost horizontal symmetry");
        }
    }

    config periodic_a = base_config(20, 16, 3, 5);
    periodic_a.boundary = boundary_condition::periodic;
    periodic_a.initial = [](double x, double y) {
        return std::sin(2.0 * 3.14159265358979323846 * x) +
               0.3 * std::cos(2.0 * 3.14159265358979323846 * y);
    };
    config periodic_b = periodic_a;
    periodic_b.initial = [](double x, double y) {
        const double shifted = x - 3.0 / 20.0;
        return std::sin(2.0 * 3.14159265358979323846 * shifted) +
               0.3 * std::cos(2.0 * 3.14159265358979323846 * y);
    };
    bench pa(periodic_a);
    bench pb(periodic_b);
    pa.run(12);
    pb.run(12);
    const auto& fa = pa.field();
    const auto& fb = pb.field();
    for (std::size_t j = 0; j < 16; ++j) {
        for (std::size_t i = 0; i < 20; ++i) {
            const std::size_t source_i = (i + 17) % 20;
            require(std::abs(fb[j * 20 + i] - fa[j * 20 + source_i]) < 1e-12,
                    "periodic solution is not translation invariant");
        }
    }
}

void test_06_energy_damping_profile() {
    config cfg = base_config(32, 24, 4, 7);
    cfg.initial = [](double x, double y) {
        return 0.1 * std::sin(3.14159265358979323846 * x) *
               std::sin(3.14159265358979323846 * y);
    };
    cfg.collect_energy = true;
    bench b(cfg);
    b.run(1000);
    const auto energy = b.stats().energy_profile;
    require(energy.size() == 1000, "energy profile has wrong size");
    require(energy.back() < energy.front() * 1.0e-6,
            "damped energy envelope did not decay sufficiently");
    for (std::size_t i = 9; i + 10 < energy.size(); i += 10) {
        require(energy[i + 10] <= energy[i] * (1.0 + 1.0e-8),
                "energy envelope increased across a 10-step window");
    }
}

void test_07_symmetry_is_preserved() {
    config cfg = base_config(41, 41, 5, 7);
    cfg.initial = [](double x, double y) {
        return std::sin(3.14159265358979323846 * x) *
               std::sin(3.14159265358979323846 * y);
    };
    bench b(cfg);
    b.run(100);
    const auto& values = b.field();
    for (std::size_t j = 0; j < 41; ++j) {
        for (std::size_t i = 0; i < 41; ++i) {
            require(std::abs(values[j * 41 + i] - values[i * 41 + j]) < 1e-12,
                    "symmetric input produced asymmetric field");
        }
    }
}

struct convergence_result {
    double error;
    double time;
};

convergence_result convergence_run(std::size_t intervals, std::size_t steps) {
    config cfg = base_config(intervals + 1, intervals + 1, 4, 7);
    cfg.gamma = 0.0;
    cfg.rho = 0.45;
    cfg.initial = [](double x, double y) {
        return std::sin(3.14159265358979323846 * x) *
               std::sin(3.14159265358979323846 * y);
    };
    const double dx = 1.0 / static_cast<double>(intervals);
    const double dt = cfg.rho * dx;
    const double omega = 3.14159265358979323846 * std::sqrt(2.0);
    cfg.initial_prev = [dt, omega](double x, double y) {
        return std::sin(3.14159265358979323846 * x) *
               std::sin(3.14159265358979323846 * y) * std::cos(omega * dt);
    };
    bench b(cfg);
    b.run(steps);

    const double time = static_cast<double>(steps) * dt;
    const double factor = std::cos(3.14159265358979323846 * std::sqrt(2.0) * time);
    const auto& values = b.field();
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t j = 1; j < intervals; ++j) {
        for (std::size_t i = 1; i < intervals; ++i) {
            const double x = static_cast<double>(i) / static_cast<double>(intervals);
            const double y = static_cast<double>(j) / static_cast<double>(intervals);
            const double exact = std::sin(3.14159265358979323846 * x) *
                                 std::sin(3.14159265358979323846 * y) * factor;
            const double difference = values[j * (intervals + 1) + i] - exact;
            sum += difference * difference;
            ++count;
        }
    }
    return {std::sqrt(sum / static_cast<double>(count)), time};
}

void test_08_second_order_convergence() {
    const auto coarse = convergence_run(24, 20);
    const auto fine = convergence_run(48, 40);
    require(std::abs(coarse.time - fine.time) < 1e-15, "convergence runs use different times");
    const double ratio = coarse.error / fine.error;
    require(ratio > 3.3 && ratio < 4.8,
            "L2 error did not decrease by approximately a factor of four: " + std::to_string(ratio));
}

void test_09_control_run_variant_12() {
    config cfg = base_config(12, 9, 1, 1);
    cfg.rho = 0.5;
    cfg.gamma = 0.05;
    cfg.initial = [](double x, double y) {
        return 0.1 * std::sin(3.14159265358979323846 * x) *
               std::sin(3.14159265358979323846 * y);
    };
    bench b(cfg);
    b.run(1);
    const double after_one = b.field()[4 * 12 + 5];
    require(std::abs(after_one - 0.09321012448061647) < 2e-15,
            "checkpoint value after step 1 does not match hand calculation");
    b.run(1);
    const double after_two = b.field()[4 * 12 + 5];
    require(std::abs(after_two - 0.08214697365488759) < 2e-15,
            "checkpoint value after step 2 does not match hand calculation");
    require(b.field()[4 * 12] == 0.0, "clamped edge node (0,4) is not zero");
}

void test_10_early_stop_by_amplitude() {
    config cfg = base_config(20, 20, 3, 5);
    cfg.initial = [](double, double) { return 0.0; };
    cfg.epsilon_amp = 1.0e-6;
    bench b(cfg);
    b.run(1000);
    require(b.steps_done() == 1, "zero field should stop after its first completed step");
}

void test_11_stop_from_another_thread() {
    config cfg = base_config(64, 64, 4, 9);
    bench* pointer = nullptr;
    std::latch reached_step(1);
    std::latch stop_called(1);
    cfg.test_after_step = [&](std::size_t step) {
        if (step == 1) {
            reached_step.count_down();
            stop_called.wait();
        }
    };
    bench b(cfg);
    pointer = &b;
    std::thread stopper([&]() {
        reached_step.wait();
        pointer->stop();
        stop_called.count_down();
    });
    b.run(1000);
    stopper.join();
    require(b.steps_done() == 1, "stop request should end after the current complete step");
}

void test_12_nan_error_does_not_deadlock() {
    config cfg = base_config(64, 48, 6, 11);
    cfg.test_nan_step = 2;
    cfg.test_nan_region = 4;
    bench b(cfg);
    bool caught = false;
    try {
        b.run(100);
    } catch (const wavebench::numerics_error& problem) {
        caught = true;
        require(problem.step() == 2, "numerics_error has wrong step");
        require(problem.region() == 4, "numerics_error has wrong region");
        require(problem.i() > 0 && problem.j() > 0, "numerics_error has invalid node");
    }
    require(caught, "injected NaN did not raise numerics_error");
    require(b.steps_done() == 1, "failed step must not be committed");
    require(b.field().size() == 64 * 48, "field is inaccessible after numerical error");
}

void test_13_regions_and_workers_in_both_directions() {
    for (const auto& pair : {std::pair<std::size_t, std::size_t>{1, 8}, {8, 2}, {3, 3}}) {
        config cfg = base_config(35, 29, pair.first, pair.second);
        bench b(cfg);
        b.run(30);
        require(b.steps_done() == 30, "worker/region combination did not finish");
    }
}

void test_14_stop_and_resume_matches_continuous_run() {
    config split_cfg = base_config(48, 40, 4, 7);
    bench* pointer = nullptr;
    bool requested = false;
    split_cfg.test_after_step = [&](std::size_t step) {
        if (step == 23 && !requested) {
            requested = true;
            pointer->stop();
        }
    };
    bench split(split_cfg);
    pointer = &split;
    split.run(60);
    require(split.steps_done() == 23, "first run did not stop at requested step");
    split.run(37);

    config full_cfg = base_config(48, 40, 4, 7);
    bench full(full_cfg);
    full.run(60);
    require(split.steps_done() == 60, "resumed run has wrong total step count");
    require_same_field(split.field(), full.field(), "stop/resume differs from continuous run");
}

void test_15_snapshot_round_trip_version_and_frequency() {
    const auto dir = temporary_directory("snapshot_test");
    config cfg = base_config(20, 18, 3, 5);
    cfg.snapshot_directory = dir;
    bench b(cfg);
    b.run(24);

    const auto automatic_file = dir / "frame_0024.bin";
    require(std::filesystem::exists(automatic_file), "automatic frame at step 24 is missing");
    snapshot_data loaded = bench::read_snapshot(automatic_file);
    require(loaded.width == 20 && loaded.height == 18 && loaded.step == 24,
            "snapshot header is incorrect");
    require_same_field(loaded.field, b.field(), "snapshot round-trip changed field values");

    const auto manual_file = dir / "manual.bin";
    b.snapshot(manual_file);
    snapshot_data manual = bench::read_snapshot(manual_file);
    require_same_field(manual.field, b.field(), "manual snapshot round-trip failed");

    {
        std::fstream file(manual_file, std::ios::binary | std::ios::in | std::ios::out);
        require(static_cast<bool>(file), "cannot reopen snapshot for version test");
        file.seekp(4);
        file.put(static_cast<char>(2));
        file.put(static_cast<char>(0));
        file.put(static_cast<char>(0));
        file.put(static_cast<char>(0));
    }
    bool caught = false;
    try { (void)bench::read_snapshot(manual_file); } catch (const error&) { caught = true; }
    require(caught, "unknown snapshot version was accepted");
}

void test_16_steps_and_metrics_agree() {
    config cfg = base_config(28, 22, 3, 6);
    cfg.collect_energy = true;
    bench b(cfg);
    b.run(17);
    const auto metrics = b.stats();
    require(b.steps_done() == 17, "steps_done is wrong");
    require(metrics.steps == 17, "stats().steps is wrong");
    require(metrics.threads == 3, "stats().threads is wrong");
    require(metrics.energy_profile.size() == 17, "energy profile length is wrong");

    config automatic_cfg = base_config(16, 16, 0, 4);
    bench automatic(automatic_cfg);
    automatic.run(1);
    require(automatic.stats().threads >= 2 && automatic.stats().threads <= 16,
            "automatic worker count must be clamped to [2,16]");
}

void test_17_stress_512_square_2000_steps() {
    const auto dir = temporary_directory("stress");
    config cfg = base_config(512, 512, 8, 16);
    cfg.snapshot_directory = dir;
    cfg.initial = [](double x, double y) {
        return 0.01 * std::sin(3.14159265358979323846 * x) *
               std::sin(3.14159265358979323846 * y);
    };
    bench b(cfg);
    b.run(2000);
    require(b.steps_done() == 2000, "stress run did not complete 2000 steps");
    require(b.field().size() == 512U * 512U, "stress field has wrong size");
    for (double value : b.field()) {
        require(std::isfinite(value), "stress run produced a non-finite value");
    }
}

void test_18_thread_sanitizer_path() {
    config cfg = base_config(80, 72, 8, 13);
    bench b(cfg);
    b.run(80);
    require(b.steps_done() == 80, "TSAN coverage run did not complete");
    for (double value : b.field()) {
        require(std::isfinite(value), "TSAN coverage run produced non-finite data");
    }
}

void test_19_accessors_reject_active_run() {
    config cfg = base_config(32, 24, 3, 5);
    std::latch reached_step(1);
    std::latch allow_run_to_continue(1);
    cfg.test_after_step = [&](std::size_t step) {
        if (step == 1) {
            reached_step.count_down();
            allow_run_to_continue.wait();
        }
    };
    bench b(cfg);
    std::thread runner([&]() { b.run(10); });
    reached_step.wait();

    bool field_rejected = false;
    try { (void)b.field(); } catch (const error&) { field_rejected = true; }
    require(field_rejected, "field() must reject access while run() is active");

    bool snapshot_rejected = false;
    try {
        b.snapshot(cfg.snapshot_directory / "not_allowed.bin");
    } catch (const error&) {
        snapshot_rejected = true;
    }
    require(snapshot_rejected, "snapshot() must reject access while run() is active");

    allow_run_to_continue.count_down();
    runner.join();
    require(b.steps_done() == 10, "run did not finish after access checks");
}

struct test_case {
    const char* name;
    void (*function)();
};

const std::array<test_case, 19> tests{{
    {"01_configuration_errors", test_01_configuration_errors},
    {"02_cfl_boundary_is_valid", test_02_cfl_boundary_is_valid},
    {"03_serial_oracle_16_by_12_50_steps", test_03_serial_oracle_16_by_12_50_steps},
    {"04_parallel_bitwise_match_256_by_256", test_04_parallel_bitwise_match_256_by_256},
    {"05_boundary_conditions", test_05_boundary_conditions},
    {"06_energy_damping_profile", test_06_energy_damping_profile},
    {"07_symmetry_is_preserved", test_07_symmetry_is_preserved},
    {"08_second_order_convergence", test_08_second_order_convergence},
    {"09_control_run_variant_12", test_09_control_run_variant_12},
    {"10_early_stop_by_amplitude", test_10_early_stop_by_amplitude},
    {"11_stop_from_another_thread", test_11_stop_from_another_thread},
    {"12_nan_error_does_not_deadlock", test_12_nan_error_does_not_deadlock},
    {"13_regions_and_workers_in_both_directions", test_13_regions_and_workers_in_both_directions},
    {"14_stop_and_resume_matches_continuous_run", test_14_stop_and_resume_matches_continuous_run},
    {"15_snapshot_round_trip_version_and_frequency", test_15_snapshot_round_trip_version_and_frequency},
    {"16_steps_and_metrics_agree", test_16_steps_and_metrics_agree},
    {"17_stress_512_square_2000_steps", test_17_stress_512_square_2000_steps},
    {"18_thread_sanitizer_path", test_18_thread_sanitizer_path},
    {"19_accessors_reject_active_run", test_19_accessors_reject_active_run}
}};

} // namespace

int main(int argc, char** argv) {
    std::string requested;
    if (argc > 1) requested = argv[1];

    int failed = 0;
    int passed = 0;
    for (const test_case& test : tests) {
        if (!requested.empty() && requested != test.name) continue;
        try {
            test.function();
            std::cout << "[PASS] " << test.name << '\n';
            ++passed;
        } catch (const std::exception& problem) {
            std::cerr << "[FAIL] " << test.name << ": " << problem.what() << '\n';
            ++failed;
        }
    }

    if (!requested.empty() && passed == 0 && failed == 0) {
        std::cerr << "Unknown test: " << requested << '\n';
        return 2;
    }
    std::cout << "Passed: " << passed << ", failed: " << failed << '\n';
    return failed == 0 ? 0 : 1;
}
