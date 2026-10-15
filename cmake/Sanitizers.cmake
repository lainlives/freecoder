# Sanitizer configuration for freecoder.

add_library(freecoder_sanitizers INTERFACE)
add_library(freecoder::sanitizers ALIAS freecoder_sanitizers)

set(_fc_sanitize "")

if(FREECODER_ENABLE_ASAN)
  list(APPEND _fc_sanitize address)
endif()

if(FREECODER_ENABLE_UBSAN)
  list(APPEND _fc_sanitize undefined)
endif()

if(FREECODER_ENABLE_TSAN)
  list(APPEND _fc_sanitize thread)
endif()

if(_fc_sanitize)
  list(JOIN _fc_sanitize "," _fc_sanitize_list)
  message(STATUS "freecoder: enabling sanitizers: ${_fc_sanitize_list}")
  target_compile_options(freecoder_sanitizers INTERFACE
    -fsanitize=${_fc_sanitize_list}
    -fno-omit-frame-pointer
  )
  target_link_options(freecoder_sanitizers INTERFACE
    -fsanitize=${_fc_sanitize_list}
  )
endif()

# LTO
add_library(freecoder_lto INTERFACE)
add_library(freecoder::lto ALIAS freecoder_lto)
if(FREECODER_ENABLE_LTO)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT _fc_ipo_ok OUTPUT _fc_ipo_msg)
  if(_fc_ipo_ok)
    target_compile_options(freecoder_lto INTERFACE
      $<$<CONFIG:Release>:-flto=auto>
      $<$<CONFIG:RelWithDebInfo>:-flto=auto>
    )
    target_link_options(freecoder_lto INTERFACE
      $<$<CONFIG:Release>:-flto=auto>
      $<$<CONFIG:RelWithDebInfo>:-flto=auto>
    )
  else()
    message(WARNING "freecoder: LTO requested but unsupported: ${_fc_ipo_msg}")
  endif()
endif()
