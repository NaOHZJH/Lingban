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
# cmake -S . -B build -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
project(desktop_pet LANGUAGES C CXX)

# 单配置生成器（Ninja）未指定时默认 Release；多配置生成器由用户选择配置。
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
  message(STATUS "No build type specified; defaulting to Release")
endif()

option(DESKTOP_PET_BUILD_PET "Build the GLFW desktop pet host" ON)
option(DESKTOP_PET_BUILD_CLIENT "Build the C++ client libraries, CLI and tests" ON)
option(DESKTOP_PET_BUILD_PLATFORM "Build the platform host (tray, settings, child processes)" ON)
option(DESKTOP_PET_BUILD_TESTS "Build C++ tests (Debug only)" ON)

# 运行产物统一放到 build/, 与 assets 同级; pet/platform/ai_service 三件并列
set(DESKTOP_PET_RUNTIME_DIR "${CMAKE_SOURCE_DIR}/build")

# Windows 可执行文件资源: 图标 + 版本信息
if(WIN32)
  enable_language(RC)
  set(DESKTOP_PET_RC_FILE "${CMAKE_SOURCE_DIR}/resources/lingban.rc")
endif()

# 单配置: 只有 Debug 生成测试/自检目标。
# 多配置 VS: 目标必须存在, 用 EXCLUDE_FROM_DEFAULT_BUILD_<CONFIG> 排除非 Debug 配置。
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

# 始终生成测试元数据：共享 build/ 时用它覆盖上一次 Debug 留下的 CTest 条目；
# 实际测试目标由上面的 DEBUG_TARGETS/TESTS_ENABLED 决定。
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

# Visual Studio 多配置: 让目标只参与 Debug 的解决方案默认构建。
# 其他生成器 / 单配置由 DESKTOP_PET_DEBUG_TARGETS 在创建目标前决定。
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
  if(WIN32)
    target_sources(desktop_pet_platform PRIVATE "${DESKTOP_PET_RC_FILE}")
    # rc 里的 ico 是相对路径, 编译器在 build 目录下执行
    target_include_directories(desktop_pet_platform PRIVATE "${CMAKE_SOURCE_DIR}/resources")
  endif()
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
                        RUNTIME_OUTPUT_DIRECTORY "${DESKTOP_PET_RUNTIME_DIR}")

  if(DESKTOP_PET_TESTS_ENABLED)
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
    desktop_pet_exclude_non_debug_configs(settings_tests)
    add_test(NAME settings_tests COMMAND settings_tests)
    set_tests_properties(settings_tests PROPERTIES CONFIGURATIONS Debug)
  endif()
endif()

# ai_service 打包: 单文件 ai_service.exe, 与 pet/platform 并列; Release 构建随 ALL 产出
option(DESKTOP_PET_BUILD_AI_SERVICE_PACKAGE "Add ai_service packaging targets" ON)
if(DESKTOP_PET_BUILD_AI_SERVICE_PACKAGE)
  find_program(DESKTOP_PET_VENV_PYTHON NAMES python.exe
               HINTS "${CMAKE_SOURCE_DIR}/.venv/Scripts" NO_DEFAULT_PATH)
  find_program(DESKTOP_PET_POWERSHELL NAMES powershell pwsh)
  if(DESKTOP_PET_VENV_PYTHON AND DESKTOP_PET_POWERSHELL)
    set(DESKTOP_PET_AI_SERVICE_EXE "${DESKTOP_PET_RUNTIME_DIR}/ai_service.exe")
    # 只跟踪源码/配置变化; 依赖装了新版等环境变化请删产物或跑显式目标
    file(GLOB_RECURSE DESKTOP_PET_AI_SERVICE_SOURCES CONFIGURE_DEPENDS
         "${CMAKE_SOURCE_DIR}/src/ai_service/*.py")
    add_custom_command(
      OUTPUT "${DESKTOP_PET_AI_SERVICE_EXE}"
      COMMAND "${DESKTOP_PET_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
              -File "${CMAKE_SOURCE_DIR}/packaging/build_ai_service_pyinstaller.ps1"
              -Python "${DESKTOP_PET_VENV_PYTHON}"
              -BuildDir "${DESKTOP_PET_RUNTIME_DIR}"
      WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
      DEPENDS "${CMAKE_SOURCE_DIR}/packaging/entry.py"
              "${CMAKE_SOURCE_DIR}/packaging/ai_service.spec"
              "${CMAKE_SOURCE_DIR}/packaging/build_ai_service_pyinstaller.ps1"
              "${CMAKE_SOURCE_DIR}/pyproject.toml"
              ${DESKTOP_PET_AI_SERVICE_SOURCES}
      COMMENT "Packaging ai_service (onefile) into ${DESKTOP_PET_AI_SERVICE_EXE}"
      USES_TERMINAL VERBATIM)
    add_custom_target(ai_service_package_pyinstaller DEPENDS "${DESKTOP_PET_AI_SERVICE_EXE}")
    # 兼容旧文档里的目标名; 新命令请用 ai_service_package_pyinstaller
    add_custom_target(ai_service_package DEPENDS ai_service_package_pyinstaller)
    # Release 构建自动产出; Debug 只编 pet/platform, 需要打包时用上面的显式目标
    if(CMAKE_CONFIGURATION_TYPES)
      add_custom_target(ai_service_exe ALL DEPENDS "${DESKTOP_PET_AI_SERVICE_EXE}")
      foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
        string(TOUPPER "${config}" config_upper)
        if(NOT config_upper STREQUAL "RELEASE")
          set_target_properties(ai_service_exe PROPERTIES EXCLUDE_FROM_DEFAULT_BUILD_${config_upper} TRUE)
        endif()
      endforeach()
    elseif(CMAKE_BUILD_TYPE STREQUAL "Release")
      add_custom_target(ai_service_exe ALL DEPENDS "${DESKTOP_PET_AI_SERVICE_EXE}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY ADDITIONAL_CLEAN_FILES
                 "${DESKTOP_PET_AI_SERVICE_EXE}" "${DESKTOP_PET_RUNTIME_DIR}/pyinstaller")
  else()
    message(STATUS "ai_service packaging skipped: .venv/Scripts/python.exe or PowerShell not found")
  endif()
endif()
