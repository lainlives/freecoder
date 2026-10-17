# ---------------------------------------------------------------------------
# freecoder core libraries and tools
# ---------------------------------------------------------------------------

# --- Core: errors, events, config, logging ----------------------------------
add_library(freecoder_core STATIC
  core/error.cpp
  core/cancellation.cpp
  core/event_bus.cpp
  core/scheduler.cpp
  core/log.cpp
  core/config.cpp
  core/diff.cpp
  core/skill.cpp
)
add_library(freecoder::core ALIAS freecoder_core)

target_include_directories(freecoder_core
  PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/generated>"
    "$<INSTALL_INTERFACE:include>"
)

target_link_libraries(freecoder_core
  PUBLIC
    nlohmann_json::nlohmann_json
    fmt::fmt
    Threads::Threads
    spdlog::spdlog
  PRIVATE
    freecoder::warnings
    freecoder::sanitizers
)

if(spdlog_FOUND)
  target_link_libraries(freecoder_core PUBLIC spdlog::spdlog)
  target_compile_definitions(freecoder_core PUBLIC FREECODER_HAVE_SPDLOG=1)
endif()

if(OpenSSL_FOUND)
  target_link_libraries(freecoder_core PUBLIC OpenSSL::Crypto)
  target_compile_definitions(freecoder_core PUBLIC FREECODER_HAVE_CRYPTO=1)
endif()

if(CURL_FOUND)
  target_link_libraries(freecoder_core PUBLIC CURL::libcurl)
  target_compile_definitions(freecoder_core PUBLIC FREECODER_HAVE_CURL=1)
endif()

if(SQLite3_FOUND)
  target_link_libraries(freecoder_core PUBLIC SQLite3::SQLite3)
  target_compile_definitions(freecoder_core PUBLIC FREECODER_HAVE_SQLITE=1)
endif()

target_compile_features(freecoder_core PUBLIC cxx_std_23)
set_target_properties(freecoder_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- Plugin runtime ----------------------------------------------------------
add_library(freecoder_plugin STATIC
  plugin/tool.cpp
  plugin/registry.cpp
  plugin/manifest.cpp
  plugin/builtin_tools.cpp
  plugin/manager.cpp
)
add_library(freecoder::plugin ALIAS freecoder_plugin)

target_include_directories(freecoder_plugin
  PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>"
)
target_link_libraries(freecoder_plugin
  PUBLIC freecoder::core
  PRIVATE
    freecoder::warnings
    freecoder::sanitizers
    ${CMAKE_DL_LIBS}
)
target_compile_features(freecoder_plugin PUBLIC cxx_std_23)
set_target_properties(freecoder_plugin PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- Agent runtime -----------------------------------------------------------
add_library(freecoder_agent STATIC
  agent/message.cpp
  agent/model.cpp
  agent/agent.cpp
  agent/session.cpp
  agent/transport.cpp
  agent/openai_compat.cpp
  agent/anthropic.cpp
  agent/registry.cpp
  agent/provider.cpp
  agent/llama_cpp.cpp
  agent/model_catalog.cpp
)
add_library(freecoder::agent ALIAS freecoder_agent)

target_include_directories(freecoder_agent
  PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/generated>"
    "$<INSTALL_INTERFACE:include>"
  PRIVATE
    llama.cpp/include
)

target_link_libraries(freecoder_agent
  PUBLIC
    freecoder::plugin
    freecoder::core
    llama
  PRIVATE
    freecoder::warnings
    freecoder::sanitizers
)

target_compile_features(freecoder_agent PUBLIC cxx_std_23)
set_target_properties(freecoder_agent PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- HTTP server + client ----------------------------------------------------
add_library(freecoder_server STATIC
  server/http.cpp
  server/api.cpp
  server/client.cpp
)
add_library(freecoder::server ALIAS freecoder_server)

target_include_directories(freecoder_server
  PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>"
)
target_link_libraries(freecoder_server
  PUBLIC freecoder::agent freecoder::core
  PRIVATE
    freecoder::warnings
    freecoder::sanitizers
    Threads::Threads
)
target_compile_features(freecoder_server PUBLIC cxx_std_23)
set_target_properties(freecoder_server PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- MCP ---------------------------------------------------------------------
add_library(freecoder_mcp STATIC
  mcp/transport.cpp
  mcp/client.cpp
  mcp/bridge.cpp
)
add_library(freecoder::mcp ALIAS freecoder_mcp)

target_include_directories(freecoder_mcp
  PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>"
)
target_link_libraries(freecoder_mcp
  PUBLIC freecoder::agent freecoder::plugin freecoder::core
  PRIVATE
    freecoder::warnings
    freecoder::sanitizers
    Threads::Threads
)
target_compile_features(freecoder_mcp PUBLIC cxx_std_23)
set_target_properties(freecoder_mcp PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- GitHub integration ------------------------------------------------------
# GitHub App device-flow auth + a REST client exposed as tools. Built whenever
# libcurl is available, since the tools need an HTTP transport.
if(CURL_FOUND)
  add_library(freecoder_github STATIC
    github/auth.cpp
    github/client.cpp
    github/tools.cpp
  )
  add_library(freecoder::github ALIAS freecoder_github)

  target_include_directories(freecoder_github
    PUBLIC
      "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
      "$<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/generated>"
      "$<INSTALL_INTERFACE:include>"
  )
  target_link_libraries(freecoder_github
    PUBLIC freecoder::agent freecoder::plugin freecoder::core
    PRIVATE
      freecoder::warnings
      freecoder::sanitizers
      Threads::Threads
  )
  target_compile_features(freecoder_github PUBLIC cxx_std_23)
  set_target_properties(freecoder_github PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# --- TUI ---------------------------------------------------------------------
add_library(freecoder_tui STATIC
  tui/line_editor.cpp
  tui/render.cpp
  tui/terminal.cpp
  tui/app.cpp
  tui/backends.cpp
)
add_library(freecoder::tui ALIAS freecoder_tui)

target_include_directories(freecoder_tui
  PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:include>"
)
target_link_libraries(freecoder_tui
  PUBLIC freecoder::sdk freecoder::server
  PRIVATE
    freecoder::warnings
    freecoder::sanitizers
    Threads::Threads
)
target_compile_features(freecoder_tui PUBLIC cxx_std_23)
set_target_properties(freecoder_tui PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- SDK façade --------------------------------------------------------------
if(FREECODER_BUILD_SDK)
  add_library(freecoder_sdk STATIC
    sdk/client.cpp
    sdk/builtin_web.cpp
    sdk/builtin_task.cpp
  )
  add_library(freecoder::sdk ALIAS freecoder_sdk)

  target_include_directories(freecoder_sdk
    PUBLIC
      "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
      "$<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/generated>"
      "$<INSTALL_INTERFACE:include>"
  )
  target_link_libraries(freecoder_sdk
    PUBLIC freecoder::agent freecoder::mcp
    PRIVATE
      freecoder::warnings
      freecoder::sanitizers
  )
  target_compile_features(freecoder_sdk PUBLIC cxx_std_23)
  set_target_properties(freecoder_sdk PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# --- CLI ---------------------------------------------------------------------
if(FREECODER_BUILD_CLI)
  add_executable(freecoder cli/main.cpp)
  target_link_libraries(freecoder
    PRIVATE
      freecoder::tui
      freecoder::sdk
      freecoder::server
      freecoder::agent
      freecoder::plugin
      freecoder::core
      freecoder::warnings
      freecoder::sanitizers
  )
  if(TARGET freecoder::github)
    target_link_libraries(freecoder PRIVATE freecoder::github)
  endif()
  target_compile_features(freecoder PRIVATE cxx_std_23)
endif()
