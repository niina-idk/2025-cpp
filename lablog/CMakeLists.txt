cmake_minimum_required(VERSION 3.16)
project(lablog_variant12 LANGUAGES CXX)

option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_library(lablog
    src/lablog.cpp
)
target_include_directories(lablog PUBLIC include)
target_compile_features(lablog PUBLIC cxx_std_17)
target_compile_options(lablog PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)

if(ENABLE_SANITIZERS)
    target_compile_options(lablog PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(lablog PUBLIC -fsanitize=address,undefined)
endif()

enable_testing()
add_executable(unit_tests tests/test_main.cpp)
target_link_libraries(unit_tests PRIVATE lablog)
target_compile_options(unit_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
add_test(NAME unit_tests COMMAND unit_tests)
