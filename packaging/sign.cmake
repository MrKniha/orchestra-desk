# CPack pre-build script (spec 14.2, 14.4): signs the staged files before they are packed.
# Runs only when the CI secrets are present; without them packages are built unsigned (spec assumption 9).
#   Windows: OD_WIN_CERT_FILE (.pfx) and OD_WIN_CERT_PASSWORD -> Authenticode with an RFC 3161 timestamp.
#   macOS:   OD_MACOS_SIGN_IDENTITY ("Developer ID Application: ...") -> codesign with the hardened runtime.
set(_stage "${CPACK_TEMPORARY_INSTALL_DIRECTORY}")

if(CMAKE_HOST_WIN32)
  if(NOT DEFINED ENV{OD_WIN_CERT_FILE} OR "$ENV{OD_WIN_CERT_FILE}" STREQUAL "")
    message(STATUS "Authenticode: no certificate, packages stay unsigned")
    return()
  endif()
  file(GLOB_RECURSE _bins "${_stage}/*.exe" "${_stage}/*.dll")
  find_program(_signtool signtool REQUIRED)
  foreach(_b IN LISTS _bins)
    execute_process(
      COMMAND "${_signtool}" sign /fd sha256 /tr http://timestamp.digicert.com /td sha256
              /f "$ENV{OD_WIN_CERT_FILE}" /p "$ENV{OD_WIN_CERT_PASSWORD}" "${_b}"
      RESULT_VARIABLE _rc OUTPUT_QUIET)
    if(NOT _rc EQUAL 0)
      message(FATAL_ERROR "signtool failed for ${_b}")
    endif()
  endforeach()
elseif(CMAKE_HOST_APPLE)
  if(NOT DEFINED ENV{OD_MACOS_SIGN_IDENTITY} OR "$ENV{OD_MACOS_SIGN_IDENTITY}" STREQUAL "")
    message(STATUS "codesign: no identity, the app stays ad-hoc signed")
    return()
  endif()
  file(GLOB _apps LIST_DIRECTORIES true "${_stage}/*.app" "${_stage}/*/*.app")
  foreach(_app IN LISTS _apps)
    execute_process(
      COMMAND codesign --force --deep --timestamp --options runtime
              --entitlements "${CPACK_OD_PACKAGING_DIR}/macos/entitlements.plist"
              --sign "$ENV{OD_MACOS_SIGN_IDENTITY}" "${_app}"
      RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
      message(FATAL_ERROR "codesign failed for ${_app}")
    endif()
  endforeach()
endif()
