# Written once by cpp-everything; yours to edit. `bridge` does not overwrite it.
cmake_minimum_required(VERSION 3.16)
project(check_port CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(CE_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(CE_NATIVE "Tune for this machine's CPU (the library then needs this CPU or newer)" OFF)
option(CE_FAST_FLOATS "Let the compiler fuse a*b+c into one instruction (faster, last-bit differences)" OFF)

if(CE_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g -O1)
  add_link_options(-fsanitize=address,undefined)
endif()

add_library(check SHARED gen/abi.cpp src/port.cpp)
target_include_directories(check PRIVATE include gen)
# Only the C functions in gen/abi.h leave the library.
set_target_properties(check PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_compile_options(check PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)
if(NOT APPLE)
  # libstdc++ gives its templates default visibility; this keeps them inside.
  target_link_options(check PRIVATE -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/gen/exports.map)
endif()
if(CE_FAST_FLOATS)
  target_compile_options(check PRIVATE -ffp-contract=fast)
else()
  # The original computes a*b+c in two rounded steps. Keep it that way so
  # results match bit for bit.
  target_compile_options(check PRIVATE -ffp-contract=off)
endif()
if(CE_NATIVE)
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag(-march=native CE_HAS_MARCH_NATIVE)
  if(CE_HAS_MARCH_NATIVE)
    target_compile_options(check PRIVATE -march=native)
  else()
    target_compile_options(check PRIVATE -mcpu=native)
  endif()
endif()
if(NOT CE_SANITIZE)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT CE_HAS_LTO OUTPUT CE_LTO_ERROR)
  if(CE_HAS_LTO)
    set_target_properties(check PROPERTIES INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
  endif()
endif()

# Replays recordings through the library's exported C functions.
add_executable(ce_driver gen/driver.cpp)
target_include_directories(ce_driver PRIVATE gen)
target_link_libraries(ce_driver PRIVATE check)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
  enable_testing()
  add_subdirectory(tests)
endif()
