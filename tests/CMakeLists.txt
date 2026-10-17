# freecoder test suite

find_package(GTest REQUIRED)

add_executable(freecoder_tests
  core/error_test.cpp
  core/event_bus_test.cpp
  core/config_test.cpp
  core/async_test.cpp
  core/diff_test.cpp
  plugin/registry_test.cpp
  plugin/manifest_test.cpp
  plugin/manager_test.cpp
  plugin/builtin_tools_test.cpp
  agent/agent_test.cpp
  agent/session_test.cpp
  agent/openai_compat_test.cpp
  agent/anthropic_test.cpp
  agent/registry_test.cpp
  agent/provider_test.cpp
  agent/llama_cpp_test.cpp
  agent/model_catalog_test.cpp
  server/http_test.cpp
  server/api_test.cpp
  mcp/mcp_test.cpp
  tui/tui_test.cpp
  tui/backend_test.cpp
  sdk/builtin_web_test.cpp
  sdk/builtin_task_test.cpp
  sdk/client_test.cpp
  github/github_test.cpp
)

target_link_libraries(freecoder_tests
  PRIVATE
    freecoder::tui
    freecoder::sdk
    freecoder::server
    freecoder::mcp
    freecoder::agent
    freecoder::plugin
    freecoder::core
    GTest::gtest
    GTest::gtest_main
    freecoder::warnings
    freecoder::sanitizers
)

if(TARGET freecoder::github)
  target_link_libraries(freecoder_tests PRIVATE freecoder::github)
endif()

target_compile_features(freecoder_tests PRIVATE cxx_std_23)

# Test helper executable: a minimal MCP stdio server.
add_executable(mcp_fake_server mcp/mcp_fake_server.cpp)
target_link_libraries(mcp_fake_server PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(mcp_fake_server PRIVATE cxx_std_23)

# Tests locate the helper next to the test binary.
target_compile_definitions(freecoder_tests
  PRIVATE FREECODER_TEST_BIN_DIR="$<TARGET_FILE_DIR:freecoder_tests>")

# Plugin discovery tests load the example/first-party modules directly.
target_compile_definitions(freecoder_tests
  PRIVATE
    FREECODER_TEST_ECHO_PLUGIN="$<TARGET_FILE:freecoder_plugin_echo>"
    FREECODER_TEST_FILETOOLS_PLUGIN="$<TARGET_FILE:freecoder_plugin_filetools>")
add_dependencies(freecoder_tests freecoder_plugin_echo freecoder_plugin_filetools)

include(GoogleTest)
gtest_discover_tests(freecoder_tests
  PROPERTIES
    LABELS "unit"
)
