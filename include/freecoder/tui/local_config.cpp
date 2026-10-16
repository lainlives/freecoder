#include "freecoder/tui/settings.hpp"

namespace freecoder::tui {

const std::vector<Setting>& get_local_catalog() {
  static const std::vector<Setting> catalog = {{
    Setting{"timeout_ms", "Response timeout (ms)", "60000", 
            SettingKind::Integer, {}, "Default timeout for API calls"},
    
    Setting{"max_context_window", "Context window size (tokens)", "8192",
            SettingKind::Integer, {}, "Maximum tokens per request"},
    
    Setting{"retry_count", "API retry attempts", "3",
            SettingKind::Integer, {}, "Number of retries on failure"},
    
    Setting{"http_timeout", "HTTP connect timeout (seconds)", "30",
            SettingKind::Integer, {}, "Connection timeout for requests"},
    
    Setting{"verbose_logging", "Enable debug logs", "false",
            SettingKind::Boolean, {"true","false"}, 
            "/config: Toggle verbosity level"},
  }};
  
  return catalog;
}

} // namespace freecoder::tui
