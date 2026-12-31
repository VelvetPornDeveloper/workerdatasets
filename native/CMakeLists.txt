cmake_minimum_required(VERSION 3.16)
project(randomx_verifier LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED RANDOMX_SRC)
  set(RANDOMX_SRC "${CMAKE_CURRENT_SOURCE_DIR}/RandomX")
endif()

add_subdirectory("${RANDOMX_SRC}" "${CMAKE_BINARY_DIR}/randomx-build" EXCLUDE_FROM_ALL)

find_package(Threads REQUIRED)

add_executable(randomx-verifier randomx_verifier.cpp)
target_include_directories(randomx-verifier PRIVATE "${RANDOMX_SRC}/src")
target_link_libraries(randomx-verifier PRIVATE randomx Threads::Threads)
