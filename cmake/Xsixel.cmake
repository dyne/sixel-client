get_filename_component(SIXEL_XSIXEL_BINARY "${SIXEL_XSIXEL_BINARY}" ABSOLUTE
  BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
if(NOT EXISTS "${SIXEL_XSIXEL_BINARY}" OR IS_DIRECTORY "${SIXEL_XSIXEL_BINARY}")
  message(FATAL_ERROR "SIXEL_XSIXEL_BINARY must point to a built Xsixel executable")
endif()
file(SIZE "${SIXEL_XSIXEL_BINARY}" xsixel_size)
if(xsixel_size LESS 64 OR xsixel_size GREATER 67108864)
  message(FATAL_ERROR "The Xsixel executable must be between 64 bytes and 64 MiB")
endif()
file(READ "${SIXEL_XSIXEL_BINARY}" xsixel_elf LIMIT 20 HEX)
if(NOT xsixel_elf MATCHES "^7f454c46020101.*(0200|0300)3e00$")
  message(FATAL_ERROR "SIXEL_XSIXEL_BINARY must be a Linux x86_64 ELF executable")
endif()

find_program(ZSTD_EXECUTABLE NAMES zstd REQUIRED)
find_package(zstd CONFIG REQUIRED)
include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(incbin
  URL https://codeload.github.com/graphitemaster/incbin/tar.gz/22061f51fe9f2f35f061f85c2b217b55dd75310d
  URL_HASH SHA256=5e98934364bbb09fa1c0cc46b612f22c87cc9d1df80dd8ea15078a69cf82cfff)
FetchContent_MakeAvailable(incbin)

set(xsixel_payload "${CMAKE_CURRENT_BINARY_DIR}/xsixel-payload.zst")
add_custom_command(OUTPUT "${xsixel_payload}"
  COMMAND "${ZSTD_EXECUTABLE}" -q -f --content-size -o "${xsixel_payload}" -- "${SIXEL_XSIXEL_BINARY}"
  DEPENDS "${SIXEL_XSIXEL_BINARY}" VERBATIM)
set(xsixel_source "${CMAKE_CURRENT_SOURCE_DIR}/src/ssh/xsixel.c")
if(MSVC)
  add_executable(sixel-incbin "${incbin_SOURCE_DIR}/incbin.c")
  set(xsixel_data "${CMAKE_CURRENT_BINARY_DIR}/xsixel-data.c")
  add_custom_command(OUTPUT "${xsixel_data}"
    COMMAND sixel-incbin -o "${xsixel_data}" "${xsixel_source}"
    DEPENDS sixel-incbin "${xsixel_source}" "${xsixel_payload}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" VERBATIM)
  target_sources(sixel-ssh PRIVATE "${xsixel_data}")
else()
  set_source_files_properties("${xsixel_source}" PROPERTIES
    OBJECT_DEPENDS "${xsixel_payload}"
    COMPILE_OPTIONS "-Wa,-I,${CMAKE_CURRENT_BINARY_DIR}")
endif()

# Preserve shell quoting through the remote account's shell, then C quoting.
set(xsixel_script "${CMAKE_CURRENT_SOURCE_DIR}/src/ssh/start-xsixel.sh")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${xsixel_script}")
file(READ "${xsixel_script}" xsixel_launch)
string(REPLACE "'" "'\\''" xsixel_launch "${xsixel_launch}")
string(REPLACE "\\" "\\\\" xsixel_launch "${xsixel_launch}")
string(REPLACE "\"" "\\\"" xsixel_launch "${xsixel_launch}")
string(REPLACE "\n" "\\n\"\n\"" xsixel_launch "${xsixel_launch}")
configure_file(src/ssh/xsixel-script.h.in xsixel-script.h @ONLY)

target_sources(sixel-ssh PRIVATE "${xsixel_source}")
target_compile_definitions(sixel-ssh PRIVATE SIXEL_HAS_XSIXEL)
target_include_directories(sixel-ssh PRIVATE "${incbin_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(sixel-ssh PRIVATE zstd::libzstd_static)
if(SIXEL_DESKTOP)
  install(FILES "${incbin_SOURCE_DIR}/UNLICENSE" DESTINATION share/sixel-client/licenses RENAME incbin.txt)
endif()
