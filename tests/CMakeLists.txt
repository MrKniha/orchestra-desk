find_package(GTest CONFIG QUIET)
if(NOT GTest_FOUND)
  find_package(GTest REQUIRED)  # FindGTest module fallback (system packages)
endif()
find_package(Qt6 ${OD_QT_MIN_VERSION} REQUIRED COMPONENTS Test)
include(GoogleTest)
# qt_standard_project_setup makes executables GUI-subsystem on Windows; tests need a console for QTest output.
set(CMAKE_WIN32_EXECUTABLE OFF)

add_executable(od_unit_tests
  unit/RedactorTest.cpp
  unit/LoggingTest.cpp
  unit/ActivityEventTest.cpp
  unit/AppContextTest.cpp
  unit/UuidTest.cpp
  unit/DatabaseTest.cpp
  unit/DbWriteQueueTest.cpp
  unit/ActivityStoreTest.cpp
  unit/ConfigStoreTest.cpp
  unit/ConversationTest.cpp
  unit/StreamParsersTest.cpp
  unit/ProvidersCoreTest.cpp
  unit/AdaptersTest.cpp
  unit/PermissionEngineTest.cpp
  unit/AuditLogTest.cpp
  unit/ToolSafetyTest.cpp
  unit/JsonRpcTest.cpp
  unit/SkillTest.cpp
  unit/AgentsCoreTest.cpp
  unit/UpdateTest.cpp)
target_link_libraries(od_unit_tests PRIVATE od::app od::infra od::core GTest::gtest GTest::gtest_main od::options)
set_target_properties(od_unit_tests PROPERTIES AUTOMOC OFF)
gtest_discover_tests(od_unit_tests DISCOVERY_MODE PRE_TEST)

qt_add_executable(od_ui_tests ui/MainWindowTest.cpp)
target_link_libraries(od_ui_tests PRIVATE od::ui Qt6::Test Qt6::Widgets od::options)
add_test(NAME ui.MainWindow COMMAND od_ui_tests)
set_tests_properties(ui.MainWindow PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(od_m2_ui_tests ui/M2WidgetsTest.cpp)
target_link_libraries(od_m2_ui_tests PRIVATE od::app od::ui Qt6::Test Qt6::Widgets od::options)
add_test(NAME ui.M2Widgets COMMAND od_m2_ui_tests)
set_tests_properties(ui.M2Widgets PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

find_package(Qt6 ${OD_QT_MIN_VERSION} REQUIRED COMPONENTS Network)
qt_add_executable(od_provider_tests
  integration/ProviderIntegrationTest.cpp
  mock_provider/MockLlmServer.cpp
  mock_provider/MockLlmServer.hpp)
target_link_libraries(od_provider_tests PRIVATE od::infra od::core Qt6::Network Qt6::Test od::options)
add_test(NAME integration.Providers COMMAND od_provider_tests)

qt_add_executable(od_updater_tests
  integration/UpdaterTest.cpp
  mock_provider/MockLlmServer.cpp
  mock_provider/MockLlmServer.hpp)
target_link_libraries(od_updater_tests PRIVATE od::app od::infra od::core Qt6::Network Qt6::Test od::options)
add_test(NAME integration.Updater COMMAND od_updater_tests)

# Sandbox escape tests (spec 13.6) run a small dependency-free probe inside the platform sandbox.
add_executable(od_sandbox_probe sandbox_probe/main.cpp)
if(WIN32)
  target_link_libraries(od_sandbox_probe PRIVATE ws2_32)
endif()
add_executable(od_sandbox_tests integration/SandboxTest.cpp)
target_link_libraries(od_sandbox_tests PRIVATE od::infra Qt6::Network GTest::gtest od::options)
target_compile_definitions(od_sandbox_tests PRIVATE OD_SANDBOX_PROBE="$<TARGET_FILE:od_sandbox_probe>")
add_dependencies(od_sandbox_tests od_sandbox_probe)
add_test(NAME integration.Sandbox COMMAND od_sandbox_tests)

qt_add_executable(od_tool_tests
  integration/ToolExecutorTest.cpp
  mock_provider/MockLlmServer.cpp
  mock_provider/MockLlmServer.hpp)
target_link_libraries(od_tool_tests PRIVATE od::infra od::core Qt6::Network Qt6::Test od::options)
target_compile_definitions(od_tool_tests PRIVATE OD_SANDBOX_PROBE="$<TARGET_FILE:od_sandbox_probe>")
add_dependencies(od_tool_tests od_sandbox_probe)
add_test(NAME integration.Tools COMMAND od_tool_tests)

if(OD_BUILD_FUZZERS)
  add_subdirectory(fuzz)
endif()

qt_add_executable(od_chat_flow_tests ui/ChatFlowTest.cpp)
target_link_libraries(od_chat_flow_tests PRIVATE od::app od::ui Qt6::Test Qt6::Widgets od::options)
add_test(NAME ui.ChatFlow COMMAND od_chat_flow_tests)
set_tests_properties(ui.ChatFlow PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# M11: translations, onboarding, settings, updates UI, safe mode.
qt_add_executable(od_release_ui_tests ui/ReleaseTest.cpp)
target_link_libraries(od_release_ui_tests PRIVATE od::app od::ui Qt6::Test Qt6::Widgets od::options)
add_test(NAME ui.Release COMMAND od_release_ui_tests)
set_tests_properties(ui.Release PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Every UI text has a Slovak translation (spec 5.12): fails when i18n/*.ts lag behind the sources.
add_test(NAME i18n.Complete COMMAND ${CMAKE_COMMAND}
  -DLUPDATE=$<TARGET_FILE:Qt6::lupdate> -DROOT=${PROJECT_SOURCE_DIR} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/i18n-check
  -P ${PROJECT_SOURCE_DIR}/cmake/CheckTranslations.cmake)

# M12 acceptance checks that need the whole app over real HTTP (spec 17).
qt_add_executable(od_acceptance_tests
  acceptance/AcceptanceTest.cpp
  mock_provider/MockLlmServer.cpp
  mock_provider/MockLlmServer.hpp)
target_link_libraries(od_acceptance_tests PRIVATE od::app od::infra od::ui Qt6::Network Qt6::Test Qt6::Widgets od::options)
add_test(NAME acceptance.Scenarios COMMAND od_acceptance_tests)
set_tests_properties(acceptance.Scenarios PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# M10 performance and load budgets (spec 12.1); label "perf" so a quick run can skip them.
qt_add_executable(od_perf_tests perf/PerfTest.cpp)
target_link_libraries(od_perf_tests PRIVATE od::app od::ui Qt6::Test Qt6::Widgets od::options)
add_test(NAME perf.Budgets COMMAND od_perf_tests)
set_tests_properties(perf.Budgets PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" LABELS perf TIMEOUT 600)

qt_add_executable(od_agent_ui_tests ui/AgentViewsTest.cpp)
target_link_libraries(od_agent_ui_tests PRIVATE od::ui Qt6::Test Qt6::Widgets od::options)
add_test(NAME ui.AgentViews COMMAND od_agent_ui_tests)
set_tests_properties(ui.AgentViews PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# MCP (spec 8): a dependency-free stdio mock server and an in-process HTTP mock.
add_executable(od_mock_mcp_server mock_mcp/stdio_main.cpp)
target_link_libraries(od_mock_mcp_server PRIVATE nlohmann_json::nlohmann_json)
qt_add_executable(od_mcp_tests
  integration/McpIntegrationTest.cpp
  mock_mcp/MockMcpHttpServer.cpp
  mock_mcp/MockMcpHttpServer.hpp)
target_link_libraries(od_mcp_tests PRIVATE od::app od::infra od::core Qt6::Network Qt6::Test od::options)
target_compile_definitions(od_mcp_tests PRIVATE OD_MOCK_MCP_SERVER="$<TARGET_FILE:od_mock_mcp_server>")
add_dependencies(od_mcp_tests od_mock_mcp_server)
add_test(NAME integration.Mcp COMMAND od_mcp_tests)

# Skills (spec 7): imports, versions, tools; scripts run the sandbox probe.
add_executable(od_skill_tests integration/SkillIntegrationTest.cpp)
target_link_libraries(od_skill_tests PRIVATE od::infra od::core libzip::zip GTest::gtest od::options)
target_compile_definitions(od_skill_tests PRIVATE OD_SANDBOX_PROBE="$<TARGET_FILE:od_sandbox_probe>")
add_dependencies(od_skill_tests od_sandbox_probe)
add_test(NAME integration.Skills COMMAND od_skill_tests)

# Projects (spec 9.1, 9.2): storage, artifacts, .odproj export/import, routing of events and audit.
add_executable(od_project_tests integration/ProjectIntegrationTest.cpp)
target_link_libraries(od_project_tests PRIVATE od::app od::infra od::core GTest::gtest GTest::gtest_main od::options)
add_test(NAME integration.Projects COMMAND od_project_tests)

# Multi-agent orchestration (spec 13.4): agents, tasks, handoffs, kill switch, restart, injection.
qt_add_executable(od_agent_tests integration/AgentIntegrationTest.cpp)
target_link_libraries(od_agent_tests PRIVATE od::app od::infra od::core Qt6::Network Qt6::Test od::options)
target_compile_definitions(od_agent_tests PRIVATE OD_SANDBOX_PROBE="$<TARGET_FILE:od_sandbox_probe>")
add_dependencies(od_agent_tests od_sandbox_probe)
add_test(NAME integration.Agents COMMAND od_agent_tests)
