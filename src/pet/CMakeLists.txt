# 桌宠宿主：GLFW + glad + stb_image + 客户端通信库。
# 产物目录由顶层 DESKTOP_PET_RUNTIME_DIR 统一给出（build/，与 build/assets 同级）。

find_package(Threads REQUIRED)

# 仓库内 GLFW：只要 Win32 + null 后端（与 headless 自检一致），不要文档/示例/安装
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_SOURCE_DIR}/third_party/glfw"
                 "${CMAKE_BINARY_DIR}/third_party/glfw" EXCLUDE_FROM_ALL)

add_library(desktop_pet_glad STATIC "${CMAKE_SOURCE_DIR}/third_party/glad/src/glad.c")
target_include_directories(desktop_pet_glad PUBLIC "${CMAKE_SOURCE_DIR}/third_party/glad/include")

# 日志被 pet 与 platform 共用, 单独成库, platform 就不用反向编译 pet 的源文件
add_library(desktop_pet_log STATIC log.cpp)
target_link_libraries(desktop_pet_log PUBLIC shell32 ole32)
target_include_directories(desktop_pet_log PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(desktop_pet_log PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(desktop_pet_log PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
endif()

# persona.md 缺失时用 ai-service 的 default.md 回退；构建期生成，避免两处手写漂移。
set(DESKTOP_PET_DEFAULT_PERSONA_FILE
    "${CMAKE_SOURCE_DIR}/src/ai_service/resources/persona/default.md")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DESKTOP_PET_DEFAULT_PERSONA_FILE}")
file(READ "${DESKTOP_PET_DEFAULT_PERSONA_FILE}" DESKTOP_PET_DEFAULT_PERSONA)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/persona_default.hpp.in"
               "${CMAKE_CURRENT_BINARY_DIR}/generated/persona_default.hpp" @ONLY)

# 除 main 之外的桌宠模块，测试工具也直接复用它
add_library(desktop_pet_pet_core STATIC
            anime.cpp
            behavior.cpp
            chat.cpp
            config.cpp
            config_ini.cpp
            dialog.cpp
            graphic.cpp
            interpolation.cpp
            persona_card.cpp)
target_include_directories(desktop_pet_pet_core
                           PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
                                  "${CMAKE_CURRENT_BINARY_DIR}/generated"
                                  "${CMAKE_SOURCE_DIR}/third_party/stb/include"
                                  "${CMAKE_SOURCE_DIR}/third_party"
                                  "${CMAKE_SOURCE_DIR}/resources")
target_compile_features(desktop_pet_pet_core PUBLIC cxx_std_20)
if(MSVC)
  # 源码里有 UTF-8 中文常量；限制在 C++ 免得传给汇编
  target_compile_options(desktop_pet_pet_core PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
endif()
target_link_libraries(
  desktop_pet_pet_core
  PUBLIC glfw desktop_pet_glad desktop_pet::client_network desktop_pet_log
         Threads::Threads
         opengl32 gdi32 user32 shell32 dwmapi winhttp ws2_32)

# legacy_stdio_definitions 只有 MSVC 的 CRT 提供，MinGW GCC 没有
if(NOT MINGW)
  target_link_libraries(desktop_pet_pet_core PUBLIC legacy_stdio_definitions)
endif()

add_executable(desktop_pet_pet pet.cpp reply_voice.cpp)
target_link_libraries(desktop_pet_pet PRIVATE desktop_pet_pet_core winmm)
add_custom_command(TARGET desktop_pet_pet POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_SOURCE_DIR}/src/robot_voice/data/UNICODE-LICENSE.txt"
          "$<TARGET_FILE_DIR:desktop_pet_pet>/UNICODE-LICENSE.txt"
  VERBATIM)
if(WIN32)
  target_sources(desktop_pet_pet PRIVATE "${DESKTOP_PET_RC_FILE}")
endif()
desktop_pet_gui_app(desktop_pet_pet) # 无控制台窗口
set_target_properties(desktop_pet_pet PROPERTIES OUTPUT_NAME pet
                     RUNTIME_OUTPUT_DIRECTORY "${DESKTOP_PET_RUNTIME_DIR}")

# 无窗口自检只在 Debug（或 VS 多配置的 Debug）生成；扫描、收发、断线重连需先起 mock 后端。
if(DESKTOP_PET_DEBUG_TARGETS)
  add_executable(desktop_pet_chat_check tools/chat_check.cpp)
  target_link_libraries(desktop_pet_chat_check PRIVATE desktop_pet_pet_core)
  set_target_properties(desktop_pet_chat_check PROPERTIES OUTPUT_NAME chat_check
                       RUNTIME_OUTPUT_DIRECTORY "${DESKTOP_PET_RUNTIME_DIR}")
  desktop_pet_exclude_non_debug_configs(desktop_pet_chat_check)

  add_executable(desktop_pet_persona_check tools/persona_check.cpp)
  target_link_libraries(desktop_pet_persona_check PRIVATE desktop_pet_pet_core)
  if(MINGW)
    target_link_options(desktop_pet_persona_check PRIVATE -municode)
  endif()
  set_target_properties(desktop_pet_persona_check PROPERTIES OUTPUT_NAME persona_check
                       RUNTIME_OUTPUT_DIRECTORY "${DESKTOP_PET_RUNTIME_DIR}")
  desktop_pet_exclude_non_debug_configs(desktop_pet_persona_check)
endif()

if(DESKTOP_PET_TESTS_ENABLED)
  add_executable(pixel_readback_tests tests/pixel_readback_tests.cpp)
  target_link_libraries(pixel_readback_tests PRIVATE desktop_pet_pet_core)
  desktop_pet_exclude_non_debug_configs(pixel_readback_tests)
  add_test(NAME pixel_readback_tests COMMAND pixel_readback_tests)
  set_tests_properties(pixel_readback_tests PROPERTIES CONFIGURATIONS Debug SKIP_RETURN_CODE 77)

  add_executable(texture_cache_tests tests/texture_cache_tests.cpp)
  target_compile_features(texture_cache_tests PRIVATE cxx_std_20)
  desktop_pet_exclude_non_debug_configs(texture_cache_tests)
  add_test(NAME texture_cache_tests COMMAND texture_cache_tests)
  set_tests_properties(texture_cache_tests PROPERTIES CONFIGURATIONS Debug)

  add_executable(animation_tests tests/animation_tests.cpp)
  target_link_libraries(animation_tests PRIVATE desktop_pet_pet_core)
  desktop_pet_exclude_non_debug_configs(animation_tests)
  add_test(NAME animation_tests COMMAND animation_tests)
  set_tests_properties(animation_tests PROPERTIES CONFIGURATIONS Debug)

  add_executable(behavior_tests tests/behavior_tests.cpp)
  target_link_libraries(behavior_tests PRIVATE desktop_pet_pet_core)
  desktop_pet_exclude_non_debug_configs(behavior_tests)
  add_test(NAME behavior_tests COMMAND behavior_tests)
  set_tests_properties(behavior_tests PROPERTIES CONFIGURATIONS Debug)

  add_executable(persona_card_tests tests/persona_card_tests.cpp)
  target_link_libraries(persona_card_tests PRIVATE desktop_pet_pet_core)
  target_compile_definitions(persona_card_tests PRIVATE
      DESKTOP_PET_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  desktop_pet_exclude_non_debug_configs(persona_card_tests)
  add_test(NAME persona_card_tests COMMAND persona_card_tests)
  set_tests_properties(persona_card_tests PROPERTIES CONFIGURATIONS Debug)
endif()
