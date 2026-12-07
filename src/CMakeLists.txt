# core: domain logic, no Qt Widgets (architecture.md §2).
add_library(od_core STATIC
  core/events/ActivityEvent.cpp)
add_library(od::core ALIAS od_core)
target_include_directories(od_core PUBLIC
  ${PROJECT_SOURCE_DIR}/include
  ${PROJECT_BINARY_DIR}/generated)
target_link_libraries(od_core PUBLIC nlohmann_json::nlohmann_json PRIVATE od::options)

# infra: OS, DB, network, logging.
add_library(od_infra STATIC
  infra/logging/Redactor.cpp
  infra/logging/JsonFormatter.cpp
  infra/logging/Log.cpp)
add_library(od::infra ALIAS od_infra)
target_link_libraries(od_infra PUBLIC od::core spdlog::spdlog PRIVATE od::options)

# ui: Qt Widgets.
add_library(od_ui STATIC
  ${PROJECT_SOURCE_DIR}/include/od/ui/MainWindow.hpp
  ui/MainWindow.cpp)
add_library(od::ui ALIAS od_ui)
target_link_libraries(od_ui PUBLIC od::core Qt6::Widgets PRIVATE od::options)

# app library (AppContext) is separate from main() so tests can construct it.
add_library(od_app STATIC app/AppContext.cpp)
add_library(od::app ALIAS od_app)
target_include_directories(od_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/app)
target_link_libraries(od_app PUBLIC od::core od::infra Qt6::Core PRIVATE od::options)

qt_add_executable(orchestra_desk WIN32 MACOSX_BUNDLE app/main.cpp)
set_target_properties(orchestra_desk PROPERTIES
  OUTPUT_NAME ${OD_APP_ID}
  MACOSX_BUNDLE_BUNDLE_NAME "${OD_APP_NAME}"
  MACOSX_BUNDLE_GUI_IDENTIFIER "app.orchestradesk"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
target_link_libraries(orchestra_desk PRIVATE od::app od::ui Qt6::Widgets od::options)
