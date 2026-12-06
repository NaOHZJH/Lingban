cmake_minimum_required(VERSION 3.20)

project(desktop_pet_client VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

# 顶层工程已定义测试变量并调用 enable_testing(); 单独配置 src/client 时自行计算。
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  option(DESKTOP_PET_BUILD_TESTS "Build C++ client tests (Debug only)" ON)
  string(TOLOWER "${CMAKE_BUILD_TYPE}" DESKTOP_PET_BUILD_TYPE_LOWER)
  set(DESKTOP_PET_DEBUG_TARGETS OFF)
  if(CMAKE_CONFIGURATION_TYPES)
    if(CMAKE_GENERATOR MATCHES "Visual Studio")
      set(DESKTOP_PET_DEBUG_TARGETS ON)
    else()
      message(STATUS "Multi-config generator is not Visual Studio; tests disabled")
    endif()
  elseif(DESKTOP_PET_BUILD_TYPE_LOWER STREQUAL "debug")
    set(DESKTOP_PET_DEBUG_TARGETS ON)
  endif()

  set(DESKTOP_PET_TESTS_ENABLED OFF)
  if(DESKTOP_PET_BUILD_TESTS AND DESKTOP_PET_DEBUG_TARGETS)
    set(DESKTOP_PET_TESTS_ENABLED ON)
  elseif(DESKTOP_PET_BUILD_TESTS)
    message(STATUS "Tests are only built in Debug; skipping test targets")
  endif()
  # 始终生成测试元数据，避免共享 build/ 时残留上一次 Debug 的 CTest 条目。
  enable_testing()
endif()

# 单独配置时顶层函数不存在，补一份相同的 VS 多配置排除逻辑。
if(NOT COMMAND desktop_pet_exclude_non_debug_configs)
  function(desktop_pet_exclude_non_debug_configs target)
    if(NOT CMAKE_CONFIGURATION_TYPES OR NOT CMAKE_GENERATOR MATCHES "Visual Studio")
      return()
    endif()
    foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
      string(TOUPPER "${config}" config_upper)
      if(NOT config_upper STREQUAL "DEBUG")
        set_target_properties(${target} PROPERTIES
                              EXCLUDE_FROM_DEFAULT_BUILD_${config_upper} TRUE)
      endif()
    endforeach()
  endfunction()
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

if(DESKTOP_PET_TESTS_ENABLED)
  add_subdirectory(tests)
endif()

