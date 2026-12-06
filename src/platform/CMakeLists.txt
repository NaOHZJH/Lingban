# 统一入口: 托盘、设置界面, 并用 CreateProcessW 托管 ai_service 与 pet
set(DESKTOP_PET_THIRD_PARTY "${CMAKE_SOURCE_DIR}/third_party")

add_executable(desktop_pet_platform platform.cpp process.cpp settings.cpp settings_window.cpp tray.cpp)
desktop_pet_gui_app(desktop_pet_platform) # 无控制台窗口
target_include_directories(desktop_pet_platform PRIVATE "${DESKTOP_PET_THIRD_PARTY}")
target_compile_features(desktop_pet_platform PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(desktop_pet_platform PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
endif()
target_link_libraries(desktop_pet_platform PRIVATE desktop_pet_log desktop_pet_character user32 gdi32
                                             shell32 ole32 ws2_32 winhttp)
set_target_properties(desktop_pet_platform PROPERTIES OUTPUT_NAME platform
                      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build")

if(DESKTOP_PET_BUILD_TESTS)
  # 只测设置读写与目录扫描, 不建窗口
  add_executable(settings_tests tests/settings_tests.cpp settings.cpp)
  target_include_directories(settings_tests PRIVATE "${DESKTOP_PET_THIRD_PARTY}")
  target_compile_features(settings_tests PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(settings_tests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
  endif()
  target_link_libraries(settings_tests PRIVATE desktop_pet_character shell32 ole32)
  add_test(NAME settings_tests COMMAND settings_tests)
endif()
