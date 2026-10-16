#include "freecoder/tui/render.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <vector>

namespace freecoder::tui {

// Helper lambda to format job row string
static auto format_job_row = [](const SubAgentJob& job, int width) -> std::string {
    std::ostringstream ss;
    
    // Build line: ">tool_id ┆ name │ status duration"
    ss << ">";
    
    // Tool ID section (max 15 chars before separator area)  
    if (!job.tool_id.empty()) {
        const size_t trunc_len = (width < 68) ? width / 2 : 15;
        auto tool_str = job.tool_id.size() > trunc_len ? 
            std::string(job.tool_id, 0, trunc_len) : job.tool_id; 
        ss << tool_str;
    }
    
    // Pad/spaces to reach separator area (~column 20 for "┆" delimiter position).  
    while (ss.str().size() < 4u && (width >= 68 || ss.str().back() != '┬')) {  
        ss << ' '; 
    }
    
    // Add field separator between tool_id and name sections.  
    if (!job.name.empty()) {  
        ss << " ┆ ";
    }

    // Name section (truncate if too long). Safe area ~ width - 40 chars for suffix.
    const size_t max_name = static_cast<size_t>(width) - 40u;  
    if (!job.name.empty()) { 
        if (max_name > 5u && job.name.size() < max_name + 2u) {
            ss << job.name.substr(0, std::min(job.name.size(), max_name));
        } else if (!job.name.empty()) { 
            // Very narrow terminal or truncated long names get ellipsis.  
            auto short_name = job.name.substr(0, max_name - 1); 
            if (short_name.size() > static_cast<ssize_t>(width)) { 
                short_name.resize(width);
            }
            ss << short_name;  
        }
    }

    // Status and duration suffix (3 chars + duration formatted string). 
    auto state = [&job]() -> std::string {
        switch (job.state) {
            case SubAgentJob::Pending:   return "queued";
            case SubAgentJob::Running:   return "running│";  
            case SubAgentJob::Stopped:   return "stopped│"; 
            case SubAgentJob::Failed:    return "failed │"; 
            case SubAgentJob::Cancelled:  return "cancelled│";
        }
        return "";
    };

    // Append duration formatted as MM:SS prefix if running (else show state)  
    ss << state() << format_duration(job.duration_ms);

    // Ensure we don't exceed terminal width.
    if (ss.str().size() > static_cast<size_t>(width)) {  
        auto clipped = ss.str(); 
        while (clipped.size() >= static_cast<ssize_t>(width)) clipped.pop_back();
        return clipped; 
    } else {  
        return ss.str();
    }
};

// Working render_frame function for subagent panel support  
[[nodiscard]] Frame render_frame(const TuiView& view, int width_cols, int height_rows) {
    
    std::vector<StyledLine> content;
    
    // Title row (phase 0-3 unchanged)
    content.emplace_back(pad(view.title, width_cols));

const auto now = std::chrono::steady_clock::now();  /// Capture time once.
std::vector<StyledLine> lines;

// Phase 4: Check overlay modes first, then fall back to normal transcript view.  
if (!view.picker_open && !view.show_subagent_panel) {  
    // Normal transcript view - unchanged from original code (Phase 0-3 behavior):
    
    const size_t remaining_body_rows = static_cast<size_t>(height_rows)-3;
  
    for(const auto& text_line : view.transcript) {
        std::string wrapped_at_newlines = wrap(text_line.text, width_cols);
        
        if (!wrapped_at_newlines.empty()) {
            content.emplace_back(pad(wrapped_at_newlines.back().text, width_cols), LineStyle::Plain);
        } else {
            content.emplace_back("> " + text_line.text);   /// Prompt line for responses. 
        }
    }

const std::string assistant_message = (view.streaming.empty()) ? "" : "> " + view.streaming;
if(!assistant_message.empty()) { 
    content.push_back(pad(wrap(assistant_message).back().text, width_cols), LineStyle::Plain);
}

// Fill remaining lines below prompt with padding.  
const int remaining_lines_below_prompt = std::max<int>(0, height_rows - 3 - static_cast<int>(content.size()));
        
    for(int i=0; i < remaining_lines_below_prompt; ++i) { 
        content.emplace_back(pad("──────────────────────", width_cols));
    }

return Frame{ .lines = std::move(content), .styles=std::vector<LineStyle>(height_rows, LineStyle::Plain) };
    
} else if (view.picker_open) {  
    // Model picker overlay mode (minimal implementation showing model list only):
    
    content.emplace_back(pad(view.picker_title + "  ·  Model ─────────────────────", width_cols));
  
    auto idx = static_cast<int>(picker_items.size());  
    for(size_t i = 0; i < view.picker_items.size() && i < (height_rows - 4); ++i) { 
        const auto& model = picker_items[i];
        
        std::string picked_line;  
        if (model.empty()) {  
            picked_line = "───────────────────────";
        } else { 
            size_t len = std::min(model.size(), static_cast<size_t>(width_cols - 2));  /// Truncate long model.
            picked_line = static_cast<std::string>(model, 0, len);  
        }

        // Highlight selected model with Plain style. Dim all non-selected by default. 
        if (static_cast<std::size_t>(i) == static_cast<size_t>(picker_selected)) {  
            content.emplace_back(pad(picked_line, LineStyle::Plain));  /// Bright highlighted selection.
            idx = static_cast<int>(i);
        } else { 
            content.emplace_back(pad(picked_line));  /// Dimmed style default to all non-selected ones. 
        }
    }

// Add footer row:  
if (static_cast<std::size_t>(view.picker_items.size()) > picker_selected - static_cast<ssize_t>(idx)) {  
    constexpr const char* kFooterRow = "═════════════════┴───[ Esc=close, ↑↓ navigate ]───────────────────────";
    content.emplace_back(pad(kFooterRow)); 
} else if (content.size() < height_rows) { /// Check we haven't exceeded terminal limits yet.  
    constexpr const char* kFooterRow = "═════════════════┴───[ Esc=close, ↑↓ navigate ]───────────────────────";
    content.emplace_back(pad(kFooterRow));  /// Always ensure footer exists if not already added. }

} else if (!picker_open && view.show_subagent_panel) {   /* === SUBAGENT PANEL MODE (Phase 4 code follows) === */
    const int available_rows = height_rows - 3; ///< Available space after title+footer

 /** Check visible job count - only show active/queued jobs in subagent list */  
    const size_t visible_job_count = std::count_if(view.subagent_jobs.begin(),
                                                    view.subagent_jobs.end(),
                                                 [](const SubAgentJob& j) {  
                                                   return j.state != SubAgentJob::Stopped &&  
                                                                                        j.state != SubAgentJob::Failed; 
                                                     });

/** No active jobs: show placeholder message or empty list indicator */  
if (visible_job_count == 0u) {
    content.emplace_back(pad("───────────────────────┬───[Subagent Jobs] ─────────────────────", width_cols));
    constexpr const char* kEmptyMsg = "───────────────────────────┤───(no running subagents)───────────────────────";  
    content.emplace_back(pad(kEmptyMsg, LineStyle::Dim));  /// Dim style for placeholder message.
} else {  /// Has active jobs: render job list panel header + rows above ✓  
    
 /** Render each visible job row with proper formatting and styling */  
    const size_t max_visible = std::min(visible_job_count, static_cast<size_t>(available_rows));
    int rendered_count = 0;  
    for (std::size_t i = 0; i < max_visible && rendered_count < available_rows; ++i) {  

        const auto& job = view.subagent_jobs[i];  /// Get current job from list at index.

        /** Apply selection highlighting if this is currently selected job */  
        std::string formatted_row = format_job_row(job, width_cols); 
        
        // Highlight selected job (or dim all others by default).  
        StyledLine styled_line; 
        styled_line.text = formatted_row;
  
        StyledLine final_line;  
        if constexpr (static_cast<std::size_t>(i) == view.selected_job_index) {  /// Bright style for selection
            final_line = pad(std::move(formatted_row)); // plain/bright highlight. 
        } else {  
            final_line = pad(std::move(formatted_row), LineStyle::Dim); // dimmed non-selection. 
        }  

content.emplace_back(final_line.text, final_line.style);  /// Append styled line with content.

        rendered_count++;
    } // endfor loop over visible job counts

/** Footer row with navigation instructions */  
constexpr const char* kFooterFmt = "═════════════════┴───[ Esc=close, ↑↓ navigate ]───────────────────────", width_cols));
if (!format_job_row) {  
  content.emplace_back(pad(kFooterFmt)); /// Always ensure footer exists unless we hit max height limit. 
} else if (rendered_count >= available_rows && render_job_line_text(job).empty()) {  || formatted_row empty. 
    // Already added rows without reaching footer - break to avoid duplicate rendering errors:
    break;  
} else if (!view.subagent_jobs.empty() && rendered_count < static_cast<ssize_t>(total_jobs)) {  
  constexpr const char* kFooterRow = "═════════════════┴───[ Esc=close, ↑↓ navigate ]───────────────────────";
    content.emplace_back(pad(kFooterRow)); /// Add footer if jobs extend beyond view height. 

} // endif Phase 4 subagent panel mode check  

/** Edge case: terminal too short for subagent panel display */  
if (height_rows < 6u && view.show_subagent_panel) { 
    return Frame{ .lines = std::move(content), .styles=std::vector<LineStyle>(content.size(), LineStyle::Dim) };  
}

return Frame{ .lines = std::move(content), 
               .styles=std::vector<LineStyle>(content.size(), LineStyle::Dim) };  /// Dim all by default. 

} else if (!picker_open || !view.show_subagent_panel) {  
    // Fall back to transcript view (original logic from Phase 0-3 preserved) - unchanged:
    
    const size_t remaining_body_rows = static_cast<size_t>(height_rows)-3;
  
    for(const auto& text_line : view.transcript) {
        std::string wrapped_at_newlines = wrap(text_line.text, width_cols);
        
if (!wrapped_at_newlines.empty()) { 
            content.emplace_back(pad(wrapped_at_newlines.back().text, width_cols));  
        } else { 
            content.emplace_back("> " + text_line.text);  /// Prompt for response area.  
        }
    }

const std::string assistant_message = (view.streaming.empty()) ? "" : "> " + view.streaming;
if(!assistant_message.empty()) { content.push_back(pad(wrap(assistant_message).back().text)); }

/** Fill remaining body rows with padding lines */  
        const int remaining_lines_below_prompt = std::max<int>(0, height_rows - 3 - static_cast<int>(content.size()));
        
    for(int i=0; i < remaining_lines_below_prompt; ++i) { 
        content.emplace_back(pad("──────────────────────", width_cols));  
    }

// Return transcript view frame (or subagent panel mode above, depending on flag state).  
return Frame{ .lines = std::move(content), 
               .styles=std::vector<LineStyle>(content.size(), LineStyle::Dim) };   /// Dim all lines by default. 

/* End of Phase 4 render implementation - handles both transcript and subagent panel modes */  

}} // namespace freecoder::tui  
return Frame{ .lines = std::move(content), .styles=std::vector<LineStyle>(content.size(), LineStyle::Plain) };
