cmake_minimum_required(VERSION 3.16)
project(jilog VERSION 1.0 LANGUAGES CXX)

option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_library(jilog src/jilog.cpp)
target_include_directories(jilog PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(jilog PUBLIC cxx_std_20)
target_compile_options(jilog PRIVATE -Wall -Wextra -Wpedantic)

if(ENABLE_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(jilog PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(jilog PUBLIC -fsanitize=address,undefined)
endif()

enable_testing()
add_executable(unit_tests tests/test_main.cpp)
target_link_libraries(unit_tests PRIVATE jilog)
add_test(NAME unit_tests COMMAND unit_tests)
