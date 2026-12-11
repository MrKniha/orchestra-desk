# Dependencies that may come from vcpkg/system packages or, as a fallback, a pinned source fetch.
# See ADR-0005. FIND_PACKAGE_ARGS makes FetchContent try find_package() first.
include(FetchContent)

# json-schema-validator (pboettch), MIT. vcpkg port: json-schema-validator.
FetchContent_Declare(nlohmann_json_schema_validator
  GIT_REPOSITORY https://github.com/pboettch/json-schema-validator.git
  GIT_TAG        2.3.0
  GIT_SHALLOW    TRUE
  EXCLUDE_FROM_ALL  # its install rules must not end up in our packages
  FIND_PACKAGE_ARGS NAMES nlohmann_json_schema_validator CONFIG)
set(JSON_VALIDATOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(JSON_VALIDATOR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(JSON_VALIDATOR_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(nlohmann_json_schema_validator)
if(TARGET nlohmann_json_schema_validator::validator)
  set(OD_JSON_SCHEMA_TARGET nlohmann_json_schema_validator::validator)
else()
  set(OD_JSON_SCHEMA_TARGET nlohmann_json_schema_validator)
endif()

# QtKeychain, BSD-3-Clause. Not taken from vcpkg: its port would build Qt from source (ADR-0004).
FetchContent_Declare(qtkeychain
  GIT_REPOSITORY https://github.com/frankosterfeld/qtkeychain.git
  GIT_TAG        0.15.0
  GIT_SHALLOW    TRUE
  EXCLUDE_FROM_ALL  # its install rules must not end up in our packages
  FIND_PACKAGE_ARGS NAMES Qt6Keychain CONFIG)
set(BUILD_WITH_QT6 ON CACHE BOOL "" FORCE)
set(BUILD_TRANSLATIONS OFF CACHE BOOL "" FORCE)
set(BUILD_TEST_APPLICATION OFF CACHE BOOL "" FORCE)
set(QTKEYCHAIN_STATIC ON CACHE BOOL "" FORCE)
block()
  set(BUILD_TESTING OFF)  # its autotest needs a live keychain daemon
  FetchContent_MakeAvailable(qtkeychain)
endblock()
if(TARGET Qt6Keychain::Qt6Keychain)
  set(OD_KEYCHAIN_TARGET Qt6Keychain::Qt6Keychain)
else()
  set(OD_KEYCHAIN_TARGET qt6keychain)
endif()
