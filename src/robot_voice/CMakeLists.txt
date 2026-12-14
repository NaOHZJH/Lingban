cmake_minimum_required(VERSION 3.20)
project(robot_voice LANGUAGES CXX)

add_library(voice_core INTERFACE)
target_compile_features(voice_core INTERFACE cxx_std_20)
add_executable(robot_voice robot_voice.cpp)
target_link_libraries(robot_voice PRIVATE voice_core)

include(CTest)
if(BUILD_TESTING)
  add_executable(voice_tests tests/core.cpp)
  target_link_libraries(voice_tests PRIVATE voice_core)
  add_executable(voice_m0 tests/m0.cpp)
  target_link_libraries(voice_m0 PRIVATE voice_core)
  add_test(NAME core COMMAND voice_tests)
  add_test(NAME selftest COMMAND robot_voice --selftest)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME cli COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.py" $<TARGET_FILE:robot_voice>)
    add_test(NAME listening_samples COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/listen.py" $<TARGET_FILE:voice_m0>
      $<TARGET_FILE:robot_voice> "${CMAKE_CURRENT_BINARY_DIR}/listen")
  endif()
endif()
