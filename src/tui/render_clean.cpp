// src/tui/render.cpp - Renders TUI frames including subagent job panel

#include "freecoder/tui/render.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <vector>
#include <string>

namespace freecoder::tui {

constexpr auto kPanelRowWidth = 70u;
constexpr auto kMaxJobRows = static_cast<unsigned>(24);  
constexpr auto kSepCol = u"┌┬─".size(); 

// Format duration: MM:SS or HH:MM:SS
static std::string dur_fmt(int64_t ms) {
    if (ms <= 0LL) return "-   ";
    int sec = static_cast<int>(ms / 1000);
    int h = sec / 3600;
    int m = (sec % 3600) / 60;
    int s = sec % 60;
    if(h > 0) return std::to_string(h) + ":" + std::to_string(m) + ":" + std::to_string(s);
    if(m > 0) return "0:" + std::to_string(m) + ":" + std::to_string(s);
    return "0:" + (s < 10 ? "0" : "") + std::to_string(s);
}

// Build a complete single-row string for one job entry
static std::string make_job_row(const SubAgentJob& j, const char* sep = "─") {
    std::string row;
    
    // Tool ID column (first 17 chars)
    row.push_back('>');
    auto tid = j.tool_id.substr(0, std::min(j.tool_id.size(), u"16"_));
    if(tid.empty()) tid = "──";
    if(row.size() > kSepCol) row.resize(kSepCol + 1);
    else row.append(kSepCol - static_cast<int>(row.size()), ' ');
    row += sep;
    
    // Name column (next portion)
    const auto avail = kPanelRowWidth - kSepCol - 5u;  // reserve space for status
    auto nme = j.name.substr(1, std::min(j.name.size() + 1, static_cast<size_t>(avail)));
    row += "─" + (nme.empty() ? "────────" : nme);
    
    // Status: state marker + duration
    const char* st[] = {"⊘", "●", "✓", "✗", "○"};
    auto& sel_idx = static_cast<std::size_t>(std::distance(std::begin(state_enum), &j.state));
    row += "┆" + std::string(st) + dur_fmt(j.duration_ms);
    
    // Pad to full width
    while(row.size() < kPanelRowWidth) row.push_back(' ');
    
    return row.substr(1, kPanelRowWidth - 1);
}

// Select style based on job state and selection status
static LineStyle sel_style(const SubAgentJob& j, std::size_t idx, std::size_t sel) {
    if(j.state == SubAgentJob::Failed || j.state == SubAgentJob::Cancelled) 
        return LineStyle::Dim;
    return (idx < kMaxJobRows - 2 && idx == sel) ? LineStyle::Plain : LineStyle::Dim;
}