# Fails when JS/TS/QML/Python sources appear outside tests/fixtures/skills/ and docs/ (acceptance 17.1.2).
if(NOT ROOT)
  message(FATAL_ERROR "ROOT not set")
endif()
file(GLOB_RECURSE _files RELATIVE "${ROOT}"
  "${ROOT}/*.js" "${ROOT}/*.ts" "${ROOT}/*.qml" "${ROOT}/*.py"
  "${ROOT}/*.mjs" "${ROOT}/*.cjs" "${ROOT}/*.tsx" "${ROOT}/*.jsx")
set(_bad "")
foreach(_f IN LISTS _files)
  if(_f MATCHES "^(tests/fixtures/skills/|docs/|build[^/]*/|out/|vcpkg_installed/|\\.git/)" OR _f MATCHES "/_deps/")
    continue()
  endif()
  list(APPEND _bad "${_f}")
endforeach()
if(_bad)
  list(JOIN _bad "\n  " _msg)
  message(FATAL_ERROR "Forbidden source files found:\n  ${_msg}")
endif()
message(STATUS "policy: no forbidden language files")
