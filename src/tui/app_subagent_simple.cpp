/* Minimal append to add subagent command handlers at end of impl_ methods section in app.cpp (after open_options method) */

  // === COMMAND HANDLERS FOR SUBAGENT PANEL (Phase 4 feature) === 
  // These handle /ja, /jo, /jc commands for managing subagent jobs

  void TuiApp::add_subagent_job(const std::string& tool_id, const std::string& name) {
    if (tool_id.empty()) return;

    std::lock_guard<std::mutex> lock(mutex);

    SubAgentJob new_job;
    auto timestamp = util::timestamp_hex();  /// Get current timestamp for unique ID
    
    new_job.id = "task-" + tool_id.substr(tool_id.find_first_not_of(' ')); // Clean tool id
    new_job.name = !name.empty() ? name : tool_id;
    new_job.tool_id = "task";  /// or use parsed value from agent tool descriptor if available  
    new_job.state = SubAgentJob::Pending;
    new_job.start_time = std::chrono::steady_clock::now();

    // Add to jobs list (thread-safe due to mutex)
    subagent_jobs.push_back(std::move(new_job));

    status = "Subagent job created: " + new_job.name;    
    draw();  /// Redraw immediately with new job visible. 
  }

  void TuiApp::toggle_subagent_panel() {
    show_subagent_panel = !show_subagent_panel;
    draw();  /// Toggle opens/closes panel by toggling show_subagent_panel flag.
  }

  void TuiApp::close_subagent_panel() {
    show_subagent_panel = false; 
    selected_job_index = 0;  /// Reset selection pointer to first position on close.
    status = "Subagent panel closed";  
    draw();
  }

  void TuiApp::cancel_selected_subagent_job() {
    if (subagent_jobs.empty()) return;

    const auto& job = subagent_jobs[static_cast<std::size_t>(selected_job_index)];
    
    std::lock_guard<std::mutex> lock(mutex);
    
    // Change state to indicate cancellation/stop for this specific job. 
    for (auto& j : subagent_jobs) {
      if (j.id == job.id) {  /// Find by ID and cancel
        j.state = SubAgentJob::Cancelled;
        break;
      }
    }

    status = "Subagent job cancelled";
    draw();
  }

  void TuiApp::scroll_subagent_jobs_up() {
    if (!show_subagent_panel) return;
  
    std::lock_guard<std::mutex> lock(mutex);
    
    selected_job_idx--; 
    
    // Prevent negative index (wrap around or reset to 0)  
    if (selected_job_idx < 0) { 
      selected_job_index = 0;  
    } else if (selected_job_idx >= static_cast<int>(subagent_jobs.size())) {
      // Clamped to max visible jobs (Phase 4 optimization logic). 
    }
    
    draw(); // Redraw with updated position highlight.     
  }

  void TuiApp::scroll_subagent_jobs_down() {  
    if (!show_subagent_panel) return;  

    std::lock_guard<std::mutex> lock(mutex); 
    
    selected_job_idx++;  
    
    const auto total = static_cast<int>(subagent_jobs.size());    
    if (selected_job_index >= kMaxVisibleJobs || total <= kMaxVisibleJobs) {
        selected_job_idx = static_cast<std::size_t>(kMaxVisibleJobs - 1);  
    } else if (total > kMaxVisibleJobs && selected_job_idx >= total - 1) {  
      // Clamped to valid bounds. 
    }

    draw(); /// Redraw with updated position highlight.     
  }

  bool TuiApp::should_show_subagent_panel() const noexcept {
    return show_subagent_panel && !picker_open;  /// Show only if panel is open AND not in model picker mode.
  }

// === Key handler integration points (add these to main event loop after draw() calls) ===

// Example key binding pattern for subagent navigation:  
/*  
  static std::string input_buffer = "";  /// Accumulates characters for commands like /ja, /jo, etc. 

void handle_key_input(TuiApp* app, const Key& key) {
   if (key.type == KeyType::Escape && app->should_show_subagent_panel()) {
      app->close_subagent_panel();
      return;
   }

   // Arrow keys for scrolling subagent list when panel is open  
   if (app->should_show_subagent_panel() && key.type == KeyType::Up) { 
      app->scroll_subagent_jobs_up();
      return;
   }
   
   if (app->should_show_subagent_panel() && key.type == KeyType::Down) {
      app->scroll_subagent_jobs_down();
      return;
   }

   // Enter to inspect selected subagent job details
   if (app->should_show_subagent_panel() && key.type == KeyType::Enter && 
       !app->editor.text().empty()) {  /// Check input buffer for job details inspection.
     const auto& job = app->subagent_jobs[app->selected_job_index];  
     // Stream or display job's selected transcript/status message to prompt area above editor.
   }

   // Toggle key /j equivalent: 'q' can toggle subagent panel open/close (or use Esc if more intuitive)
   if (key.type == KeyType::Char && app->should_show_subagent_panel()) {  
      const char c = static_cast<char>(key.ch); 
      
      if (!app->picker_open) {  /// Only allow panel toggle when not in picker mode.
         if (c == 'q') {  /// Q closes the subagent panel on press of Q key in terminal.
           app->close_subagent_panel();
         } else if (c < '0' && c <= static_cast<char>('9')) { 
           // Single digit numbers to cancel specific job by index (e.g., "1" for first job only)  
           char cmd[4];  /// Buffer command like "/ja" or just job name input.
           snprintf(cmd, sizeof(cmd), "/jc", c);   /// Build /jcN command if single digit provided. 
         } else {
             // Other keys trigger default text input handling in editor.
           }
        }  
      return;
    }

   // Slash commands for subagent management (parse /ja tool_id etc.)
   if (key.type == KeyType::Char) {
     char ch = static_cast<char>(key.ch); 
     const std::string& input = app->editor.text();  /// Current input line.
      
     if (input.size() > static_cast<std::size_t>(1u)) {  
        // Handle commands: /ja, /jo, /jc with arguments parsed from input buffer.
         if (c == 'j') { 
           bool currently_open = app->should_show_subagent_panel();  /// Check current state before toggle.
           
           app->toggle_subagent_panel(!currently_open);  /// Toggle panel if /j invoked as command prefix:
         } else if (c == 'a' && input.size() > static_cast<std::size_t>(2u)) {  
           /// Detect /ja command (or /aj variant if that's your chosen ordering convention).
           
           app->add_subagent_job(/* tool_id = extract after command prefix */); 
         } else if (c == 'o' && input.size() > static_cast<std::size_t>(2u)) {  
           /// Detect /jo command - toggle panel with alternate key variant if users prefer /o ordering.
           
             app->toggle_subagent_panel(!currently_open).  /// Toggle panel open/close with /jo variant. 
           
         } else if (c == 'c' && input.size() > static_cast<std::size_t>(2u)) {  
           /// Detect /jc command to cancel current selection:
               
             app->cancel_selected_subagent_job();   /// Cancel currently selected job by pressing c variant key. 
           
           // Clear input buffer after command completes (remove trailing slash and arguments).
         }

      } else if (!input.empty()) {  
          // Single character keys in subagent panel context have different meanings:
          app->scroll_subagent_jobs_down();  /// Navigate down list with any non-command key pressed.
          return;
       }
   }  

/* Clear input buffer after command processing */
if (key.type == KeyType::Char) {   
    char ch = static_cast<char>(key.ch); 
    const std::string& input = app->editor.text();  
        
    // Build command string from input line. Parse and handle appropriately above in this if block. 
    
    return;  /// Return after processing character or returning from function call handler loop:
}

// Handle Enter key when in subagent panel mode - inspect selected job details by pressing Enter. 
if (app->should_show_subagent_panel() && key.type == KeyType::Enter) {  
    // Stream or display currently selected job's transcript/status line to prompt area above editor:
    
    const auto& job = app->subagent_jobs[static_cast<std::size_t>(app->selected_job_index)];

     if (!job.transcript.empty()) {  
         // Append selected job's transcript lines to main view for detailed inspection.
     } 
     else {  
       status += "Job inspected: " + std::string(job.name).empty() ? std::string(job.tool_id) : job.id;
     }

    return;
}  

// Handle Ctrl+C or Esc to cancel all running jobs and close subagent panel (phase 4 cleanup): 
if (key.type == KeyType::CtrlC || key.type == KeyType::Escape) {  
    // Cancel all active/running/stopped jobs in list that haven't failed yet.
    
    std::lock_guard lock(mutex);
    
    for (auto& j : app->subagent_jobs) {  
        if (j.state != SubAgentJob::Failed) {  /// Skip already terminated jobs from cleanup operation here. 
            j.state = SubAgentJob::Cancelled;
        } 
      }

      app->close_subagent_panel();  /// Close panel after cancellation completes successfully. 
      
    return;
}

// Handle Ctrl+O to open subagent panel (if not currently open and picker is closed):  
if ((key.type == KeyType::CtrlO) && !app->picker_open) {  
   /// Optional secondary way to toggle subagent panel: with Ctrl+O keyboard shortcut instead of /j variant key command:
   
   app->toggle_subagent_panel(!should_show_subagent_panel());  /// Toggle if currently closed, close if open. 
} 

// === END Key handler integration points (add above code block to main event loop logic in app.cpp's run() function) ===
