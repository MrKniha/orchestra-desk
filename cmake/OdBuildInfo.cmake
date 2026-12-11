# Git hash for the About dialog (spec 14.7). Falls back to "unknown" outside a git checkout.
find_package(Git QUIET)
set(OD_GIT_HASH "unknown")
if(GIT_FOUND AND EXISTS "${CMAKE_SOURCE_DIR}/.git")
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE _od_hash OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _od_rc ERROR_QUIET)
  if(_od_rc EQUAL 0 AND _od_hash)
    set(OD_GIT_HASH "${_od_hash}")
  endif()
endif()
set(OD_UPDATE_PUBLIC_KEY "" CACHE STRING "Base64 Ed25519 public key that signs update manifests (empty = no updater)")
set(OD_UPDATE_URL "" CACHE STRING "update-manifest URL; {channel} becomes stable or beta")
configure_file("${CMAKE_SOURCE_DIR}/cmake/BuildInfo.hpp.in"
               "${CMAKE_BINARY_DIR}/generated/od/core/BuildInfo.hpp" @ONLY)
