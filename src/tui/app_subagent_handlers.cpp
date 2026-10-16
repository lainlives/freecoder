// Add these methods to TuiApp::Impl after line ~205 in app.cpp

void Impl::handle_subagent_key(const Key& key) {
  switch (key.type) {
    case KeyType::Escape:
      show_subagent_panel = false;
      selected_job_idx = 0;
      draw();
      return;
    
    case KeyType::Up:
      if (!subagent_jobs.empty()) {
        int current = static_cast<int>(selected_job_idx);
        current--;
        // Wrap to bottom or clamp to valid range
        const auto max_visible = kMaxVisibleJobs - 1u;
        if (current < 0) {
          current = selected_job_idx;  /// Keep at last visible or 0
        }
        selected_job_idx = static_cast<std::size_t>(std::max(0LL, 
            static_cast<int64_t>(selected_job_idx < kMaxVisibleJobs ? 
                               current : std::min(max_visible - 1u, max_visible))));
        draw();
      }
      return;
    
    case KeyType::Down: {
      if (subagent_jobs.empty()) return;
      
      const auto terminal_height = std::cin.isatty(fileno(stderr)) ? 24 : 10;
      const auto max_visible = kMaxVisibleJobs - 1u;
      int current = static_cast<int>(selected_job_idx);
      current++;
      
      // Clamp to available jobs within viewport
      std::size_t total = subagent_jobs.size();
      const auto viewport_limit = std::min(total, max_visible);
      
      if (current >= static_cast<int>(viewport_limit)) {
        selected_job_idx = viewport_limit - 2;   /// Stay before footer
      } else {
        selected_job_idx = static_cast<std::size_t>(current);
      }
      draw();
    } return;
    
    case KeyType::Enter:
      if (!subagent_jobs.empty() && 
          static_cast<std::size_t>(selected_job_idx) < subagent_jobs.size()) {
        const auto& job = subagent_jobs[selected_job_idx];
        // Could inspect job or show transcript here
        status = "Inspected: " + job.name;
      }
      return;
      
    default:
      return;
  }
}

// Add after Impl{} draw() method - before options handling
void TuiApp::handle_subagent_key(const Key& key) {
  // Delegate to impl_->handle_subagent_key
  handle_subagent_key(key);
}
