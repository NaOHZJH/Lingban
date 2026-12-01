cmake_minimum_required(VERSION 3.20)

project(desktop_pet LANGUAGES CXX)

option(DESKTOP_PET_BUILD_CLIENT "Build the C++ client libraries and tools" ON)

if(DESKTOP_PET_BUILD_CLIENT)
  enable_testing()
  add_subdirectory(src/client)
endif()
