cmake_minimum_required(VERSION 3.20)
project(sixel-term VERSION 0.1.0 LANGUAGES C)

add_library(sixel-core STATIC src/sixel/sixel.c src/sixel/palette.c)
target_include_directories(sixel-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(sixel-core PUBLIC c_std_11)
target_compile_options(sixel-core PRIVATE -Wall -Wextra -Wpedantic)
option(SIXEL_SANITIZERS "Instrument headless targets with ASan and UBSan" OFF)
if(SIXEL_SANITIZERS)
  if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "SIXEL_SANITIZERS requires GCC or Clang")
  endif()
  target_compile_options(sixel-core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(sixel-core PUBLIC -fsanitize=address,undefined)
endif()

add_executable(sixel-fixture-compare src/fixture_compare.c)
target_compile_features(sixel-fixture-compare PRIVATE c_std_11)
if(MSVC)
  target_compile_options(sixel-fixture-compare PRIVATE /W4)
else()
  target_compile_options(sixel-fixture-compare PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_executable(sixel-replay-test tests/replay_sixel.c)
  target_link_libraries(sixel-replay-test PRIVATE sixel-core)
  add_executable(sixel-decoder-unit tests/decoder_unit.c)
  target_link_libraries(sixel-decoder-unit PRIVATE sixel-core)
  add_test(NAME decoder-unit COMMAND sixel-decoder-unit)
  add_test(NAME decoder-goldens
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_decoder.py"
      "$<TARGET_FILE:sixel-replay-test>" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
      "${CMAKE_CURRENT_BINARY_DIR}/decoder-golden-report.json")
  add_test(NAME fixture-contract
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_fixtures.py"
      "$<TARGET_FILE:sixel-fixture-compare>" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
endif()
