# The feature tour: one small program per family of C++ features, each a test.
# Built and run by the top-level project (`ctest`), or on its own:
#   cmake -S examples/mental-model -B build-tour && cmake --build build-tour && ctest --test-dir build-tour
cmake_minimum_required(VERSION 3.16)
project(cpp_tour CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Threads REQUIRED)
enable_testing()
foreach(name 01_ownership 02_vector 03_types 04_algorithms 05_concurrency 06_coroutines 07_errors_and_polymorphism)
  add_executable(tour_${name} tour/${name}.cpp)
  target_compile_options(tour_${name} PRIVATE -Wall -Wextra -Wpedantic)
  target_link_libraries(tour_${name} PRIVATE Threads::Threads)
  add_test(NAME tour_${name} COMMAND tour_${name})
endforeach()
