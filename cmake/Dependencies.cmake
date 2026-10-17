# External dependency discovery for freecoder.
#
# Third-party libraries are discovered via find_package and, where the upstream
# package does not export a namespaced target, an alias is created so that
# consumers can uniformly link `freecoder::<dep>`.

include(CMakeFindDependencyMacro)
include(FeatureSummary)
include(FetchContent)

# ---- Threads (Internal OS feature - remains find_package) ------------------
find_package(Threads REQUIRED)

# ---- nlohmann_json (required) ----------------------------------------------
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    # Remove OVERRIDE_FIND_PACKAGE. FIND_PACKAGE_ARGS handles this implicitly.
    FIND_PACKAGE_ARGS 3.11.3 REQUIRED
)

# ---- fmt (required) --------------------------------------------------------
FetchContent_Declare(
    fmt
    GIT_REPOSITORY https://github.com/fmtlib/fmt.git
    GIT_TAG        10.2.1
    FIND_PACKAGE_ARGS 10.2.1 REQUIRED
)

# ---- spdlog (required) -----------------------------------------------------
FetchContent_Declare(
    spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG        v1.11.0
    FIND_PACKAGE_ARGS 1.11.0 REQUIRED
)

FetchContent_MakeAvailable(nlohmann_json fmt spdlog)



# ---- OpenSSL / crypto (optional) -------------------------------------------
if(FREECODER_ENABLE_CRYPTO)
  find_package(OpenSSL 3.0 QUIET)
  add_feature_info("OpenSSL" OpenSSL_FOUND "crypto, hashing and TLS helpers")
  if(NOT OpenSSL_FOUND)
    set(FREECODER_ENABLE_CRYPTO OFF)
  endif()
endif()

# ---- libcurl / network (optional) ------------------------------------------
if(FREECODER_ENABLE_NETWORK)
  find_package(CURL QUIET)
  add_feature_info("libcurl" CURL_FOUND "HTTP/network transports")
  if(NOT CURL_FOUND)
    set(FREECODER_ENABLE_NETWORK OFF)
  endif()
endif()

# ---- SQLite3 / storage (optional) ------------------------------------------
if(FREECODER_ENABLE_SQLITE)
  find_package(SQLite3 QUIET)
  add_feature_info("SQLite3" SQLite3_FOUND "local persistence and KV storage")
  if(NOT SQLite3_FOUND)
    set(FREECODER_ENABLE_SQLITE OFF)
  endif()
endif()

# ---- GTest / tests (optional) ----------------------------------------------
if(FREECODER_BUILD_TESTS)
  find_package(GTest QUIET)
  add_feature_info("GTest" GTest_FOUND "unit testing framework")
  if(NOT GTest_FOUND)
    message(WARNING "freecoder: GTest not found; disabling tests.")
    set(FREECODER_BUILD_TESTS OFF)
  endif()
endif()
