cmake_minimum_required(VERSION 3.16)
project(wavebench_variant12 LANGUAGES CXX)

option(ENABLE_ASAN_UBSAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)

if(ENABLE_ASAN_UBSAN AND ENABLE_TSAN)
    message(FATAL_ERROR "Choose either ENABLE_ASAN_UBSAN or ENABLE_TSAN")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

add_library(wavebench
    src/wavebench.cpp
)
target_include_directories(wavebench PUBLIC include)
target_link_libraries(wavebench PUBLIC Threads::Threads)
target_compile_options(wavebench PRIVATE -Wall -Wextra -Wpedantic)

add_executable(unit_tests
    tests/test_main.cpp
)
target_link_libraries(unit_tests PRIVATE wavebench Threads::Threads)
target_compile_options(unit_tests PRIVATE -Wall -Wextra -Wpedantic)

if(ENABLE_ASAN_UBSAN)
    foreach(target wavebench unit_tests)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -O1 -g)
        target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endforeach()
endif()

if(ENABLE_TSAN)
    foreach(target wavebench unit_tests)
        target_compile_options(${target} PRIVATE -fsanitize=thread -fno-omit-frame-pointer -O2 -g)
        target_link_options(${target} PRIVATE -fsanitize=thread)
    endforeach()
endif()

enable_testing()

set(WAVEBENCH_TEST_NAMES
    01_configuration_errors
    02_cfl_boundary_is_valid
    03_serial_oracle_16_by_12_50_steps
    04_parallel_bitwise_match_256_by_256
    05_boundary_conditions
    06_energy_damping_profile
    07_symmetry_is_preserved
    08_second_order_convergence
    09_control_run_variant_12
    10_early_stop_by_amplitude
    11_stop_from_another_thread
    12_nan_error_does_not_deadlock
    13_regions_and_workers_in_both_directions
    14_stop_and_resume_matches_continuous_run
    15_snapshot_round_trip_version_and_frequency
    16_steps_and_metrics_agree
    17_stress_512_square_2000_steps
    18_thread_sanitizer_path
    19_accessors_reject_active_run
)

foreach(test_name IN LISTS WAVEBENCH_TEST_NAMES)
    add_test(NAME ${test_name} COMMAND unit_tests ${test_name})
endforeach()

set_tests_properties(11_stop_from_another_thread 12_nan_error_does_not_deadlock
    13_regions_and_workers_in_both_directions 19_accessors_reject_active_run PROPERTIES TIMEOUT 10)
set_tests_properties(17_stress_512_square_2000_steps PROPERTIES TIMEOUT 240 LABELS "stress")
set_tests_properties(18_thread_sanitizer_path PROPERTIES LABELS "thread")
