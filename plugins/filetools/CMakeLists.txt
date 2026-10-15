# First-party plugin: filesystem tools, authored with the C++ plugin SDK.

add_library(freecoder_plugin_filetools MODULE
  filetools.cpp
)

set_target_properties(freecoder_plugin_filetools PROPERTIES
  PREFIX ""
  OUTPUT_NAME "filetools"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
  POSITION_INDEPENDENT_CODE ON
)

target_include_directories(freecoder_plugin_filetools
  PRIVATE
    "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(freecoder_plugin_filetools
  PRIVATE
    freecoder::plugin
    freecoder::core
    freecoder::warnings
)

target_compile_features(freecoder_plugin_filetools PRIVATE cxx_std_23)

# Ship the manifest next to the module so `--plugin-dir` discovers the pair.
add_custom_command(TARGET freecoder_plugin_filetools POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/filetools.freecoder.plugin"
          "$<TARGET_FILE_DIR:freecoder_plugin_filetools>/filetools.freecoder.plugin"
  COMMENT "Copying filetools manifest next to the plugin module"
)
