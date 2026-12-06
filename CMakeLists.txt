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
  enable_testing()
  add_subdirectory(src/client)
endif()

if(DESKTOP_PET_BUILD_PET OR DESKTOP_PET_BUILD_PLATFORM)
  add_subdirectory(src/character)
endif()

if(DESKTOP_PET_BUILD_PET)
  add_subdirectory(src/pet)
endif()

if(DESKTOP_PET_BUILD_PLATFORM)
  add_subdirectory(src/platform)
endif()
