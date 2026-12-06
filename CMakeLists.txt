cmake_minimum_required(VERSION 3.20)

# 编译器优先级：Clang > MSVC(cl) > MinGW GCC。
# 显式 -DCMAKE_C_COMPILER/-DCMAKE_CXX_COMPILER、CC/CXX 环境变量、CMake 工具链文件
# 或 Visual Studio 生成器（自带 MSVC）时不做探测，交给 CMake 自己选。
if(WIN32
   AND NOT DEFINED CMAKE_C_COMPILER
   AND NOT DEFINED CMAKE_CXX_COMPILER
   AND NOT DEFINED ENV{CC}
   AND NOT DEFINED ENV{CXX}
   AND NOT DEFINED CMAKE_TOOLCHAIN_FILE
   AND NOT("${CMAKE_GENERATOR}" MATCHES "Visual Studio"))
  find_program(DESKTOP_PET_CLANG NAMES clang)
  find_program(DESKTOP_PET_CLANGXX NAMES clang++)
  find_program(DESKTOP_PET_CL NAMES cl)
  find_program(DESKTOP_PET_GCC NAMES gcc)
  find_program(DESKTOP_PET_GXX NAMES g++)
  if(DESKTOP_PET_CLANG AND DESKTOP_PET_CLANGXX)
    set(CMAKE_C_COMPILER "${DESKTOP_PET_CLANG}")
    set(CMAKE_CXX_COMPILER "${DESKTOP_PET_CLANGXX}")
  elseif(DESKTOP_PET_CL AND NOT "$ENV{INCLUDE}" STREQUAL "")
    # cl 需要 VS 开发者命令行的 INCLUDE/LIB，否则连标准头都找不到
    set(CMAKE_C_COMPILER "${DESKTOP_PET_CL}")
    set(CMAKE_CXX_COMPILER "${DESKTOP_PET_CL}")
  elseif(DESKTOP_PET_GCC AND DESKTOP_PET_GXX)
    set(CMAKE_C_COMPILER "${DESKTOP_PET_GCC}")
    set(CMAKE_CXX_COMPILER "${DESKTOP_PET_GXX}")
  else()
    message(STATUS "No clang/cl/gcc found, using CMake's default compiler detection")
  endif()
endif()

# C 用于 GLFW/glad，C++ 用于 pet 与通信库。也可以直接指定工具链：
#   cmake -S . -B build -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
project(desktop_pet LANGUAGES C CXX)

option(DESKTOP_PET_BUILD_PET "Build the GLFW desktop pet host" ON)
option(DESKTOP_PET_BUILD_CLIENT "Build the C++ client libraries, CLI and tests" ON)
option(DESKTOP_PET_BUILD_PLATFORM "Build the platform host (tray, settings, child processes)" ON)
option(DESKTOP_PET_BUILD_TESTS "Build C++ tests" ON)

enable_testing()

# 产品入口按 GUI 子系统链接: 直接运行时不再弹控制台窗口。入口函数仍是 main(),
# 所以 MSVC/clang 要显式指定 mainCRTStartup; MinGW 的 -mwindows 自带 WinMain 包装。
# 命令行工具与测试不调用这个函数, 保留控制台输出。
function(desktop_pet_gui_app target)
  if(MINGW)
    target_link_options(${target} PRIVATE -mwindows)
    return()
  endif()
  set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE TRUE) # clang: -Xlinker /subsystem:windows
  if(MSVC)
    target_link_options(${target} PRIVATE /ENTRY:mainCRTStartup)
  else()
    target_link_options(${target} PRIVATE -Xlinker /entry:mainCRTStartup)
  endif()
endfunction()

if(DESKTOP_PET_BUILD_PET AND NOT DESKTOP_PET_BUILD_CLIENT)
  # pet 链接 client 的网络与控制器，关掉客户端就编不出 pet
  message(STATUS "pet needs the client library, enabling DESKTOP_PET_BUILD_CLIENT")
  set(DESKTOP_PET_BUILD_CLIENT ON)
endif()

if(DESKTOP_PET_BUILD_CLIENT)
  add_subdirectory(src/client)
endif()

if(DESKTOP_PET_BUILD_PET)
  add_subdirectory(src/pet)
endif()

if(DESKTOP_PET_BUILD_PLATFORM)
  # 统一入口: 托盘、设置界面, 并用 CreateProcessW 托管 ai_service 与 pet
  set(DESKTOP_PET_PLATFORM_DIR "${CMAKE_SOURCE_DIR}/src/platform")
  add_executable(desktop_pet_platform
                 "${DESKTOP_PET_PLATFORM_DIR}/platform.cpp"
                 "${DESKTOP_PET_PLATFORM_DIR}/process.cpp"
                 "${DESKTOP_PET_PLATFORM_DIR}/service.cpp"
                 "${DESKTOP_PET_PLATFORM_DIR}/settings.cpp"
                 "${DESKTOP_PET_PLATFORM_DIR}/settings_window.cpp"
                 "${DESKTOP_PET_PLATFORM_DIR}/tray.cpp")
  desktop_pet_gui_app(desktop_pet_platform) # 无控制台窗口
  target_include_directories(desktop_pet_platform PRIVATE "${DESKTOP_PET_PLATFORM_DIR}"
                                                          "${CMAKE_SOURCE_DIR}/src/pet/include"
                                                          "${CMAKE_SOURCE_DIR}/third_party")
  target_compile_features(desktop_pet_platform PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(desktop_pet_platform PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
  endif()
  target_link_libraries(desktop_pet_platform PRIVATE desktop_pet_log user32 gdi32 shell32 ole32 ws2_32
                                               winhttp)
  set_target_properties(desktop_pet_platform PROPERTIES OUTPUT_NAME platform
                        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build")

  if(DESKTOP_PET_BUILD_TESTS)
    # 只测设置读写与目录扫描, 不建窗口
    add_executable(settings_tests "${DESKTOP_PET_PLATFORM_DIR}/tests/settings_tests.cpp"
                                  "${DESKTOP_PET_PLATFORM_DIR}/settings.cpp")
    target_include_directories(settings_tests PRIVATE "${DESKTOP_PET_PLATFORM_DIR}"
                                                      "${CMAKE_SOURCE_DIR}/third_party")
    target_compile_features(settings_tests PRIVATE cxx_std_20)
    if(MSVC)
      target_compile_options(settings_tests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
    endif()
    target_link_libraries(settings_tests PRIVATE shell32 ole32)
    add_test(NAME settings_tests COMMAND settings_tests)
  endif()
endif()
