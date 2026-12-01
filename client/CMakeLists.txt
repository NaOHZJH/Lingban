cmake_minimum_required(VERSION 3.20)

project(desktop_pet_client VERSION 0.1.0 LANGUAGES CXX)

option(DESKTOP_PET_FETCH_BOOST
       "Download Boost 1.86.0 with FetchContent when no local Boost is found" ON)
option(DESKTOP_PET_BUILD_TESTS "Build C++ client tests" ON)
set(DESKTOP_PET_BOOST_ROOT
    ""
    CACHE PATH
    "Local Boost 1.86 install prefix or source root; empty uses find_package/CMAKE_PREFIX_PATH")

if(MSVC)
  # Source and test files contain UTF-8 literals. Restrict to C++ so the flag
  # is never passed to MASM.
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
endif()

find_package(Threads REQUIRED)

set(_desktop_pet_boost_components json asio beast)

add_library(desktop_pet_client_protocol STATIC src/protocol.cpp)
add_library(desktop_pet::client_protocol ALIAS desktop_pet_client_protocol)
target_include_directories(
  desktop_pet_client_protocol
  PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_compile_features(desktop_pet_client_protocol PUBLIC cxx_std_17)

set(_desktop_pet_boost_ready FALSE)

if(DESKTOP_PET_BOOST_ROOT)
  if(EXISTS "${DESKTOP_PET_BOOST_ROOT}/CMakeLists.txt")
    set(BOOST_INCLUDE_LIBRARIES
        ${_desktop_pet_boost_components}
        CACHE STRING "Boost libraries to configure" FORCE)
    add_subdirectory("${DESKTOP_PET_BOOST_ROOT}"
                     "${CMAKE_CURRENT_BINARY_DIR}/_deps/boost-local" EXCLUDE_FROM_ALL)
    set(_desktop_pet_boost_ready TRUE)
  else()
    list(PREPEND CMAKE_PREFIX_PATH "${DESKTOP_PET_BOOST_ROOT}")
  endif()
endif()

if(NOT _desktop_pet_boost_ready)
  find_package(Boost 1.86 CONFIG QUIET COMPONENTS ${_desktop_pet_boost_components})
  if(Boost_FOUND)
    set(_desktop_pet_boost_ready TRUE)
  endif()
endif()

if(NOT _desktop_pet_boost_ready)
  if(NOT DESKTOP_PET_FETCH_BOOST)
    message(
      FATAL_ERROR
        "Boost 1.86 was not found. Set DESKTOP_PET_BOOST_ROOT to a local Boost prefix/source tree, or enable DESKTOP_PET_FETCH_BOOST.")
  endif()
  include(FetchContent)
  if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
  endif()
  set(BOOST_INCLUDE_LIBRARIES
      ${_desktop_pet_boost_components}
      CACHE STRING "Boost libraries to configure" FORCE)
  FetchContent_Declare(
    boost
    URL https://github.com/boostorg/boost/releases/download/boost-1.86.0/boost-1.86.0-cmake.tar.xz
    URL_HASH SHA256=2c5ec5edcdff47ff55e27ed9560b0a0b94b07bd07ed9928b476150e16b0efc57)
  FetchContent_MakeAvailable(boost)
endif()

target_link_libraries(desktop_pet_client_protocol PUBLIC Boost::json)

add_library(desktop_pet_client_network STATIC
            src/backend_client.cpp
            src/controller.cpp)
add_library(desktop_pet::client_network ALIAS desktop_pet_client_network)
target_include_directories(
  desktop_pet_client_network
  PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_compile_features(desktop_pet_client_network PUBLIC cxx_std_17)
target_link_libraries(
  desktop_pet_client_network
  PUBLIC desktop_pet::client_protocol Boost::json Boost::asio Boost::beast
         Threads::Threads)
if(WIN32)
  target_link_libraries(desktop_pet_client_network PUBLIC ws2_32)
endif()

add_executable(desktop_pet_ws_cli tools/ws_cli.cpp)
target_link_libraries(desktop_pet_ws_cli PRIVATE desktop_pet::client_network)
if(MINGW)
  # MinGW needs this to use the wmain entry point and UTF-16 command line.
  target_link_options(desktop_pet_ws_cli PRIVATE -municode)
endif()
# Development-only tool: intentionally no install() rule.

if(DESKTOP_PET_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(MSVC)
  target_compile_options(desktop_pet_client_network PRIVATE /bigobj)
endif()
