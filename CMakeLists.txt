cmake_minimum_required(VERSION 3.20)
project(threadpool_prep CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(concurrency INTERFACE)
target_include_directories(concurrency INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(concurrency INTERFACE /W4 $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wpedantic>)

# Sanitizer helper: cmake -B build -DSANITIZE=thread,address
if(SANITIZE)
  if(MSVC)
    message(WARNING "MSVC has no TSan/ASan equivalent; use clang-cl on Windows")
  else()
    string(REPLACE "," ";" SAN_LIST "${SANITIZE}")
    foreach(s ${SAN_LIST})
      target_compile_options(concurrency INTERFACE -fsanitize=${s} -fno-omit-frame-pointer)
      target_link_options(concurrency INTERFACE -fsanitize=${s})
    endforeach()
  endif()
endif()

add_executable(stress_test tests/stress_test.cpp)
target_link_libraries(stress_test PRIVATE concurrency)

add_executable(benchmark tests/benchmark.cpp)
target_link_libraries(benchmark PRIVATE concurrency)

add_executable(bug_hunt examples/bug_hunt.cpp)
target_link_libraries(bug_hunt PRIVATE concurrency)
