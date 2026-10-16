cmake_minimum_required(VERSION 3.20)

# ---------------------------------------------------------------------------
# freecoder — a C++ port of opencode
#
# An independent, from-scratch C++ reimplementation inspired by the opencode
# agent architecture. NOT affiliated with or endorsed by the opencode project.
# See README.md for details.
# ---------------------------------------------------------------------------

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

project(
  freecoder
  VERSION 0.1.0
  DESCRIPTION "A C++ agent runtime and plugin platform (opencode-inspired)"
  HOMEPAGE_URL "https://github.com/lainlives/freecoder"
  LANGUAGES C CXX
)

# Detect if running with ROCm compiler
if(CMAKE_CXX_COMPILER_ID STREQUAL "HIP")
  set(FREECODER_ENABLE_HIP ON CACHE BOOL "" FORCE)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "HIPCC")
  set(FREECODER_ENABLE_HIP ON CACHE BOOL "" FORCE)
endif()
# ---- Global language settings ---------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE
      "RelWithDebInfo"
      CACHE STRING "Build type" FORCE
  )
endif()

set_property(
  CACHE CMAKE_BUILD_TYPE
  PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel
)

# ---- Options & toolchain ---------------------------------------------------
include(ProjectOptions)
include(CompilerWarnings)
include(Sanitizers)
include(Dependencies)

# ---- Output directories ----------------------------------------------------
set(FREECODER_OUTPUT_DIR "${CMAKE_BINARY_DIR}/out")
foreach(cfg IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${cfg} "${FREECODER_OUTPUT_DIR}/bin")
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${cfg} "${FREECODER_OUTPUT_DIR}/lib")
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${cfg} "${FREECODER_OUTPUT_DIR}/lib")
endforeach()

# ---- Version header --------------------------------------------------------
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/include/freecoder/version.hpp.in"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/freecoder/version.hpp"
  @ONLY
)

# ---- Subdirectories --------------------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_subdirectory(llama.cpp)

# Ensure llama.cpp uses C++17 or higher (required for std::none_of etc.)
set_target_properties(llama PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

add_subdirectory(src)

if(FREECODER_BUILD_PLUGINS)
  add_subdirectory(plugins)
endif()

if(FREECODER_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# ---- Summary ---------------------------------------------------------------
include(FeatureSummary)
feature_summary(WHAT ENABLED_FEATURES DESCRIPTION "Enabled features:")
