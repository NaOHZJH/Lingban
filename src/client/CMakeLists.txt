cmake_minimum_required(VERSION 3.20)

project(desktop_pet_client VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

# 顶层工程已定义该选项并调用 enable_testing(); 单独配置 src/client 时自行补上
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  option(DESKTOP_PET_BUILD_TESTS "Build C++ client tests" ON)
  enable_testing()
endif()

if(NOT WIN32)
  message(
    FATAL_ERROR
      "The client speaks WebSocket through WinHTTP, which only exists on Windows.")
endif()

# Vendored single-header dependency: third_party/nlohmann/json.hpp (v3.12.0).
set(DESKTOP_PET_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party")

if(MSVC)
  # Source and test files contain UTF-8 literals. Restrict to C++ so the flag
  # is never passed to MASM.
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8>" "$<$<COMPILE_LANGUAGE:CXX>:/Zc:preprocessor>")
endif()

find_package(Threads REQUIRED)

add_library(desktop_pet_client_protocol STATIC protocol.cpp)
add_library(desktop_pet::client_protocol ALIAS desktop_pet_client_protocol)
target_include_directories(
  desktop_pet_client_protocol
  PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  PRIVATE "${DESKTOP_PET_THIRD_PARTY}")
target_compile_features(desktop_pet_client_protocol PUBLIC cxx_std_20)

add_library(desktop_pet_client_network STATIC
            backend_client.cpp
            controller.cpp)
add_library(desktop_pet::client_network ALIAS desktop_pet_client_network)
target_include_directories(
  desktop_pet_client_network
  PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_compile_features(desktop_pet_client_network PUBLIC cxx_std_20)
target_link_libraries(
  desktop_pet_client_network
  PUBLIC desktop_pet::client_protocol Threads::Threads winhttp)

add_executable(desktop_pet_ws_cli tools/ws_cli.cpp)
target_link_libraries(desktop_pet_ws_cli PRIVATE desktop_pet::client_network)
if(MINGW)
  # MinGW needs this to use the wmain entry point and UTF-16 command line.
  target_link_options(desktop_pet_ws_cli PRIVATE -municode)
endif()
# Development-only tool: intentionally no install() rule.

if(DESKTOP_PET_BUILD_TESTS)
  add_subdirectory(tests)
endif()

