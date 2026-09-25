cmake_minimum_required(VERSION 3.10)
project(SortingLibrary VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

cmake_minimum_required(VERSION 3.10)
project(SortingLibrary VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(SortingLibrary SHARED
    src/sorting_lib.cpp
)

target_include_directories(SortingLibrary PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(WIN32)
    target_compile_definitions(SortingLibrary PRIVATE SORTING_LIB_EXPORTS)
endif()

set_target_properties(SortingLibrary PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

add_executable(sorting_example
    examples/main.cpp
)

target_link_libraries(sorting_example PRIVATE SortingLibrary)

add_custom_command(TARGET sorting_example POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:SortingLibrary>
        $<TARGET_FILE_DIR:sorting_example>
)
