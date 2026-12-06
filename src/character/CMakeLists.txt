# 共享角色卡模型：Python 服务、platform、pet 使用同一份 JSON 契约。
add_library(desktop_pet_character STATIC card.cpp)
target_include_directories(desktop_pet_character
                           PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
                                  "${CMAKE_SOURCE_DIR}/third_party")
target_compile_features(desktop_pet_character PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(desktop_pet_character PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
endif()

if(DESKTOP_PET_BUILD_TESTS)
  enable_testing()
  add_executable(character_tests tests/character_tests.cpp)
  target_link_libraries(character_tests PRIVATE desktop_pet_character)
  if(MSVC)
    target_compile_options(character_tests PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
  endif()
  add_test(NAME character_tests COMMAND character_tests)
endif()
