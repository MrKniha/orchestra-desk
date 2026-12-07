# Project-wide warning and sanitizer settings, applied through an INTERFACE target.
add_library(od_options INTERFACE)
add_library(od::options ALIAS od_options)

if(MSVC)
  target_compile_options(od_options INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus /external:W0)
  if(OD_WARNINGS_AS_ERRORS)
    target_compile_options(od_options INTERFACE /WX)
  endif()
else()
  target_compile_options(od_options INTERFACE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual)
  if(OD_WARNINGS_AS_ERRORS)
    target_compile_options(od_options INTERFACE -Werror)
  endif()
endif()

if(OD_ENABLE_ASAN AND OD_ENABLE_TSAN)
  message(FATAL_ERROR "ASan and TSan cannot be combined")
endif()

if(OD_ENABLE_ASAN)
  if(MSVC)
    target_compile_options(od_options INTERFACE /fsanitize=address)
  else()
    target_compile_options(od_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(od_options INTERFACE -fsanitize=address,undefined)
  endif()
endif()

if(OD_ENABLE_TSAN)
  target_compile_options(od_options INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
  target_link_options(od_options INTERFACE -fsanitize=thread)
endif()

if(OD_BUILD_FUZZERS)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "OD_BUILD_FUZZERS needs Clang (libFuzzer)")
  endif()
  # Coverage instrumentation for all our code; only the fuzz executables link the libFuzzer main.
  target_compile_options(od_options INTERFACE -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
  target_link_options(od_options INTERFACE -fsanitize=address,undefined)
endif()
