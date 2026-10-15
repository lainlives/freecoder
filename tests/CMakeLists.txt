# freecoder test suite

find_package(GTest REQUIRED)

add_executable(freecoder_tests
  core/error_test.cpp
  core/event_bus_test.cpp
  core/config_test.cpp
  core/async_test.cpp
  plugin/registry_test.cpp
  agent/agent_test.cpp
  agent/session_test.cpp
  agent/openai_compat_test.cpp
  agent/anthropic_test.cpp
  agent/registry_test.cpp
  agent/provider_test.cpp
)

target_link_libraries(freecoder_tests
  PRIVATE
    freecoder::sdk
    freecoder::agent
    freecoder::plugin
    freecoder::core
    GTest::gtest
    GTest::gtest_main
    freecoder::warnings
    freecoder::sanitizers
)

target_compile_features(freecoder_tests PRIVATE cxx_std_23)

include(GoogleTest)
gtest_discover_tests(freecoder_tests
  PROPERTIES
    LABELS "unit"
)
