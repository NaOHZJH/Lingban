# 桌宠宿主：GLFW + glad + stb_image + 客户端通信库。
# 产物写到 build/，与 build/assets 同级，双击或从该目录启动才能读到素材。
set(DESKTOP_PET_RUNTIME_DIR "${CMAKE_SOURCE_DIR}/build")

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

# 除 main 之外的桌宠模块，测试工具也直接复用它
add_library(desktop_pet_pet_core STATIC
            anime.cpp
            chat.cpp
            config.cpp
            config_ini.cpp
            dialog.cpp
            graphic.cpp
            interpolation.cpp
            proactive.cpp)
target_include_directories(desktop_pet_pet_core
                           PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
                                  "${CMAKE_SOURCE_DIR}/third_party/stb/include")
# proactive.cpp 读取 platform.json 需要随仓库分发的 nlohmann/json 单头文件
target_include_directories(desktop_pet_pet_core PRIVATE "${CMAKE_SOURCE_DIR}/third_party")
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

add_executable(desktop_pet_pet pet.cpp)
target_link_libraries(desktop_pet_pet PRIVATE desktop_pet_pet_core)
desktop_pet_gui_app(desktop_pet_pet) # 无控制台窗口
set_target_properties(desktop_pet_pet PROPERTIES OUTPUT_NAME pet
                     RUNTIME_OUTPUT_DIRECTORY "${DESKTOP_PET_RUNTIME_DIR}")

# 无窗口自检：扫描、收发、断线重连，需要先起 python -m ai_service --mock
add_executable(desktop_pet_chat_check tools/chat_check.cpp)
target_link_libraries(desktop_pet_chat_check PRIVATE desktop_pet_pet_core)
set_target_properties(desktop_pet_chat_check PROPERTIES OUTPUT_NAME chat_check
                     RUNTIME_OUTPUT_DIRECTORY "${DESKTOP_PET_RUNTIME_DIR}")

if(DESKTOP_PET_BUILD_TESTS)
  add_executable(animation_tests tests/animation_tests.cpp)
  target_link_libraries(animation_tests PRIVATE desktop_pet_pet_core)
  add_test(NAME animation_tests COMMAND animation_tests)

  add_executable(proactive_tests tests/proactive_tests.cpp)
  target_link_libraries(proactive_tests PRIVATE desktop_pet_pet_core)
  add_test(NAME proactive_tests COMMAND proactive_tests)
endif()
