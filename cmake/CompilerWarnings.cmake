# Compiler warning configuration for freecoder.
#
# Provides a single INTERFACE target, `freecoder::warnings`, that consumers
# link against to inherit a consistent warning policy.

add_library(freecoder_warnings INTERFACE)
add_library(freecoder::warnings ALIAS freecoder_warnings)

set(_fc_warnings "")

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  list(
    APPEND
    _fc_warnings
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wnon-virtual-dtor
    -Wold-style-cast
    -Wcast-align
    -Wunused
    -Woverloaded-virtual
    -Wconversion
    -Wsign-conversion
    -Wdouble-promotion
    -Wformat=2
    -Wundef
    -Wnull-dereference
    # Designated initializers intentionally omit trailing members.
    -Wno-missing-field-initializers
  )

  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    list(APPEND _fc_warnings -Wmisleading-indentation -Wduplicated-cond -Wlogical-op)
  endif()

  if(FREECODER_WARNINGS_AS_ERRORS)
    list(APPEND _fc_warnings -Werror)
  endif()
elseif(MSVC)
  list(APPEND _fc_warnings /W4 /permissive-)
  if(FREECODER_WARNINGS_AS_ERRORS)
    list(APPEND _fc_warnings /WX)
  endif()
endif()

target_compile_options(freecoder_warnings INTERFACE ${_fc_warnings})

# Third-party dependencies should never trip the project warning policy.
target_compile_definitions(freecoder_warnings INTERFACE
  $<$<BOOL:${FREECODER_WARNINGS_AS_ERRORS}>:FREECODER_WERROR=1>
)
