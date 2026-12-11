# core: domain logic, no Qt Widgets (architecture.md §2).
od_embed_text(${PROJECT_BINARY_DIR}/generated/od/core/config/EmbeddedConfig.hpp od::core::config::embedded
  kSchema=${PROJECT_SOURCE_DIR}/resources/config/config.schema.json
  kDefaults=${PROJECT_SOURCE_DIR}/resources/config/config.defaults.json)

od_embed_text(${PROJECT_BINARY_DIR}/generated/od/core/skills/EmbeddedSkillSchema.hpp od::core::skills::embedded
  kSkillSchema=${PROJECT_SOURCE_DIR}/resources/skills/skill.schema.json)

add_library(od_core STATIC
  ${PROJECT_SOURCE_DIR}/include/od/core/events/EventBus.hpp
  core/events/ActivityEvent.cpp
  core/events/EventBus.cpp
  core/util/Uuid.cpp
  core/util/AtomicFile.cpp
  ${PROJECT_SOURCE_DIR}/include/od/core/util/Inbox.hpp
  core/util/Inbox.cpp
  core/config/ConfigStore.cpp
  core/chat/Chat.cpp
  core/providers/Provider.cpp
  core/providers/Retry.cpp
  core/providers/Context.cpp
  core/providers/MockProvider.cpp
  core/tools/Tool.cpp
  core/tools/ITool.cpp
  core/tools/Paths.cpp
  core/tools/Diff.cpp
  core/tools/Untrusted.cpp
  ${PROJECT_SOURCE_DIR}/include/od/core/tools/ToolExecutor.hpp
  core/tools/ToolExecutor.cpp
  core/permissions/Permission.cpp
  core/mcp/JsonRpc.cpp
  ${PROJECT_SOURCE_DIR}/include/od/core/mcp/McpConnection.hpp
  core/mcp/McpConnection.cpp
  core/mcp/McpTools.cpp
  core/skills/Skill.cpp
  core/projects/Project.cpp
  core/agents/Agents.cpp
  core/agents/TaskGraph.cpp
  core/agents/Handoff.cpp
  core/audit/Audit.cpp
  core/update/Update.cpp)
add_library(od::core ALIAS od_core)
target_include_directories(od_core PUBLIC
  ${PROJECT_SOURCE_DIR}/include
  ${PROJECT_BINARY_DIR}/generated)
target_link_libraries(od_core
  PUBLIC nlohmann_json::nlohmann_json Qt6::Core
  PRIVATE ${OD_JSON_SCHEMA_TARGET} yaml-cpp::yaml-cpp od::options)

# infra: OS, DB, network, logging.
add_library(od_infra STATIC
  infra/logging/Redactor.cpp
  infra/logging/JsonFormatter.cpp
  infra/logging/Log.cpp
  infra/db/Database.cpp
  infra/db/DbWriteQueue.cpp
  infra/db/AppSchema.cpp
  infra/db/ActivityRepository.cpp
  infra/db/AuditRepository.cpp
  infra/db/ConversationRepository.cpp
  infra/db/DbReadPool.cpp
  infra/db/ArtifactRepository.cpp
  infra/db/AgentRepository.cpp
  infra/archive/Zip.cpp
  infra/projects/ProjectStore.cpp
  infra/keychain/KeychainSecretStore.cpp
  infra/net/StreamParsers.cpp
  infra/net/HttpClient.cpp
  infra/providers/Adapters.cpp
  infra/providers/HttpModelProvider.cpp
  infra/tools/BuiltinTools.cpp
  infra/mcp/McpTransports.cpp
  infra/skills/SkillStore.cpp
  infra/skills/SkillTools.cpp
  infra/updater/Updater.cpp)
add_library(od::infra ALIAS od_infra)
target_sources(od_infra PRIVATE infra/sandbox/Sandbox.cpp)
if(WIN32)
  target_sources(od_infra PRIVATE infra/sandbox/SandboxWindows.cpp)
  target_link_libraries(od_infra PRIVATE userenv)
else()
  target_sources(od_infra PRIVATE infra/sandbox/PosixConfinement.cpp)
  if(APPLE)
    target_sources(od_infra PRIVATE infra/sandbox/SandboxMac.cpp)
  else()
    target_sources(od_infra PRIVATE infra/sandbox/SandboxLinux.cpp)
  endif()
endif()
target_link_libraries(od_infra
  PUBLIC od::core spdlog::spdlog Qt6::Core Qt6::Network
  PRIVATE SQLite::SQLite3 ${OD_KEYCHAIN_TARGET} libzip::zip OpenSSL::Crypto od::options)

# ui: Qt Widgets.
add_library(od_ui STATIC
  ${PROJECT_SOURCE_DIR}/include/od/ui/MainWindow.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/Sidebar.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/SettingsDialog.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/AboutDialog.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/theme/Theme.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/mascot/Mascot.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/chat/ChatView.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/chat/Composer.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/permissions/PermissionDialog.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/activity/ActivityPanel.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/mcp/McpPanel.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/skills/SkillsDialog.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/projects/ProjectPages.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/agents/AgentDialogs.hpp
  ${PROJECT_SOURCE_DIR}/include/od/ui/agents/AgentViews.hpp
  ui/MainWindow.cpp
  ui/Sidebar.cpp
  ui/SettingsDialog.cpp
  ui/AboutDialog.cpp
  ui/theme/Theme.cpp
  ui/mascot/Mascot.cpp
  ui/markdown/CodeTokenizer.cpp
  ui/markdown/MarkdownRenderer.cpp
  ui/chat/ChatView.cpp
  ui/chat/Composer.cpp
  ui/permissions/PermissionDialog.cpp
  ui/activity/ActivityPanel.cpp
  ui/mcp/McpPanel.cpp
  ui/skills/SkillsDialog.cpp
  ui/projects/ProjectPages.cpp
  ui/agents/AgentDialogs.cpp
  ui/agents/AgentViews.cpp)
add_library(od::ui ALIAS od_ui)
target_link_libraries(od_ui PUBLIC od::core Qt6::Widgets PRIVATE md4c::md4c od::options)

# app library (AppContext) is separate from main() so tests can construct it.
add_library(od_app STATIC
  app/AppContext.cpp
  app/ActivityModel.cpp
  app/ChatModels.cpp
  app/ChatController.cpp
  app/Shell.cpp
  app/ShellProjects.cpp
  app/ShellAgents.cpp
  app/UiWatchdog.cpp
  app/UiWatchdog.hpp
  app/Translations.cpp
  app/Translations.hpp
  app/UpdateManager.cpp
  app/UpdateManager.hpp
  app/ProviderService.cpp
  app/McpManager.cpp
  app/ProjectsManager.cpp
  app/AgentManager.cpp
  app/OrchestratorTools.cpp)
add_library(od::app ALIAS od_app)
target_include_directories(od_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/app)
target_link_libraries(od_app PUBLIC od::core od::infra od::ui Qt6::Widgets PRIVATE od::options)

# Translations (spec 5.12): i18n/*.ts -> .qm, embedded under :/i18n. Refresh the .ts files with the od_lupdate target.
set(OD_TS_FILES ${PROJECT_SOURCE_DIR}/i18n/orchestra-desk_sk.ts ${PROJECT_SOURCE_DIR}/i18n/orchestra-desk_en.ts)
set(OD_QM_FILES)
foreach(_ts IN LISTS OD_TS_FILES)
  get_filename_component(_name ${_ts} NAME_WE)
  set(_qm ${CMAKE_CURRENT_BINARY_DIR}/i18n/${_name}.qm)
  add_custom_command(OUTPUT ${_qm}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/i18n
    COMMAND $<TARGET_FILE:Qt6::lrelease> -silent ${_ts} -qm ${_qm}
    DEPENDS ${_ts} VERBATIM)
  list(APPEND OD_QM_FILES ${_qm})
endforeach()
qt_add_resources(od_app od_translations PREFIX /i18n BASE ${CMAKE_CURRENT_BINARY_DIR}/i18n FILES ${OD_QM_FILES})
set(_od_lupdate_args -no-obsolete -locations none -I ${PROJECT_SOURCE_DIR}/include -I ${CMAKE_CURRENT_SOURCE_DIR}/app
  ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/include -source-language en)
add_custom_target(od_lupdate
  COMMAND $<TARGET_FILE:Qt6::lupdate> ${_od_lupdate_args} -target-language sk -ts ${PROJECT_SOURCE_DIR}/i18n/orchestra-desk_sk.ts
  COMMAND $<TARGET_FILE:Qt6::lupdate> ${_od_lupdate_args} -target-language en -pluralonly -ts ${PROJECT_SOURCE_DIR}/i18n/orchestra-desk_en.ts
  COMMENT "Updating i18n/*.ts from the sources" VERBATIM)

qt_add_executable(orchestra_desk WIN32 MACOSX_BUNDLE app/main.cpp)
set_target_properties(orchestra_desk PROPERTIES
  OUTPUT_NAME ${OD_APP_ID}
  MACOSX_BUNDLE_BUNDLE_NAME "${OD_APP_NAME}"
  MACOSX_BUNDLE_GUI_IDENTIFIER "app.orchestradesk"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
target_link_libraries(orchestra_desk PRIVATE od::app Qt6::Widgets od::options)
# Application icon (spec 14.2, 14.4); packaging/icons is rendered by od-render-icons.
if(WIN32)
  target_sources(orchestra_desk PRIVATE ${PROJECT_SOURCE_DIR}/packaging/windows/orchestra-desk.rc)
elseif(APPLE)
  set(_od_icns ${PROJECT_SOURCE_DIR}/packaging/icons/orchestra-desk.icns)
  target_sources(orchestra_desk PRIVATE ${_od_icns})
  set_source_files_properties(${_od_icns} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_target_properties(orchestra_desk PROPERTIES MACOSX_BUNDLE_ICON_FILE orchestra-desk.icns)
endif()
qt_add_resources(orchestra_desk od_app_icon PREFIX /icons BASE ${PROJECT_SOURCE_DIR}/packaging/icons
  FILES ${PROJECT_SOURCE_DIR}/packaging/icons/orchestra-desk-256.png)

# Release helper: Ed25519 keys and signed update manifests (spec 14.5). Not installed.
add_executable(od_update_sign tools/update_sign.cpp)
set_target_properties(od_update_sign PROPERTIES OUTPUT_NAME od-update-sign WIN32_EXECUTABLE OFF)
target_link_libraries(od_update_sign PRIVATE od::infra od::options)

# Maintainer tool: renders packaging/icons from the mascot. Run it again when the mascot changes.
qt_add_executable(od_render_icons tools/render_icons.cpp)
set_target_properties(od_render_icons PROPERTIES OUTPUT_NAME od-render-icons WIN32_EXECUTABLE OFF MACOSX_BUNDLE OFF)
target_link_libraries(od_render_icons PRIVATE od::ui Qt6::Widgets od::options)
