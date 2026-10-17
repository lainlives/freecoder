# Project-wide build options for freecoder.

option(FREECODER_BUILD_TESTS "Build the freecoder test suite" ON)
option(FREECODER_BUILD_CLI "Build the freecoder CLI executable" ON)
option(FREECODER_BUILD_PLUGINS "Build example plugins" ON)
option(FREECODER_BUILD_SDK "Build the shared SDK library" ON)

option(FREECODER_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(FREECODER_ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(FREECODER_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(FREECODER_ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(FREECODER_ENABLE_LTO "Enable link-time optimization" OFF)

option(FREECODER_ENABLE_NETWORK "Enable network transports (libcurl)" ON)
option(FREECODER_ENABLE_SQLITE "Enable SQLite-backed storage" ON)
option(FREECODER_ENABLE_CRYPTO "Enable OpenSSL-backed crypto" ON)
option(FREECODER_ENABLE_GRPC "Enable gRPC transport" OFF)

# Detect sanitizer support from the active compiler.
if(FREECODER_ENABLE_ASAN OR FREECODER_ENABLE_UBSAN OR FREECODER_ENABLE_TSAN)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(
      WARNING
        "Sanitizers are only supported with GCC/Clang; disabling sanitizer options."
    )
    set(FREECODER_ENABLE_ASAN OFF)
    set(FREECODER_ENABLE_UBSAN OFF)
    set(FREECODER_ENABLE_TSAN OFF)
  endif()
endif()

if(FREECODER_ENABLE_ASAN AND FREECODER_ENABLE_TSAN)
  message(FATAL_ERROR "AddressSanitizer and ThreadSanitizer are mutually exclusive.")
endif()

# ---- GPU support options ---------------------------------------------------
option(FREECODER_ENABLE_HIP "Enable HIP (ROCm) support" OFF)
option(FREECODER_ENABLE_VULKAN "Enable Vulkan support" OFF)

if(FREECODER_ENABLE_HIP)
  message(STATUS "Enabling HIP/ROCm support")
  
  # Detect HIP installation
  find_package(HIP QUIET)
  
  if(HIP_FOUND)
    message(STATUS "Found HIP compiler: ${HIPCC}")
    add_compile_definitions(FREECODER_HAVE_HIP=1)
    # Enable ggml HIP backend
    set(GGML_HIP ON CACHE BOOL "" FORCE)
    # Propagate HIP variables to downstream packages (needed for llama.cpp)
    if(DEFINED HIP_CXX_COMPILER)
      list(APPEND CMAKE_MODULE_PATH "${HIP_CXX_COMPILER}/../../../lib/cmake/hip")
    endif()
  else()
    message(WARNING "HIP/ROCm requested but HIP not found in standard locations. Check HIP_ROOT_DIR environment variable.")
    add_compile_definitions(FREECODER_HAVE_HIP=0)
  endif()
  message(STATUS "HIP detection complete (FREECODER_HAVE_HIP=${FREECODER_HAVE_HIP})")
else()
  message(STATUS "HIP/ROCm support disabled")
endif()

if(FREECODER_ENABLE_VULKAN)
  message(STATUS "Enabling Vulkan support")
  find_package(Vulkan REQUIRED)
  
  add_compile_definitions(FREECODER_HAVE_VULKAN=1)
  add_library(freecoder::vulkan ALIAS freecoder::agent)
else()
  message(STATUS "Vulkan support disabled")
endif()

# ---- llama.cpp / ML backend options ----------------------------------------
option(FREECODER_ENABLE_LLAMA "Enable llama.cpp model loader (default: ON)" ON)
option(FREECODER_USE_MINIGW_WINDOWS "Use MinGW for Windows builds (CPU only backend)" OFF)
