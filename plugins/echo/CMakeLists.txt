# Example dynamic plugin built as a shared module.

add_library(freecoder_plugin_echo MODULE
  echo_plugin.cpp
)

set_target_properties(freecoder_plugin_echo PROPERTIES
  PREFIX ""
  OUTPUT_NAME "echo"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)

target_include_directories(freecoder_plugin_echo
  PRIVATE
    "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(freecoder_plugin_echo
  PRIVATE
    freecoder::plugin
    freecoder::core
    freecoder::warnings
)

target_compile_features(freecoder_plugin_echo PRIVATE cxx_std_23)
set_target_properties(freecoder_plugin_echo PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Convenience: expose the output directory of example plugins to the CLI.
set(FREECODER_EXAMPLE_PLUGIN_DIR "${FREECODER_OUTPUT_DIR}/lib"
    CACHE INTERNAL "Directory containing example plugin modules")
