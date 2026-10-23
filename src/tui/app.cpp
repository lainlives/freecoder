#include "freecoder/tui/app.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "freecoder/tui/keys.hpp"
#include "freecoder/tui/line_editor.hpp"
#include "freecoder/tui/render.hpp"
#include "freecoder/tui/settings.hpp"
#include "freecoder/tui/terminal.hpp"

namespace freecoder::tui {

namespace {

constexpr const char* kSpinnerFrames[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};

[[nodiscard]] std::string format_duration(int64_t ms) {
  const auto whole_s = ms / 1000;
  const auto tenths = (ms % 1000) / 100;
  return std::to_string(whole_s) + "." + std::to_string(tenths) + "s";
}

}  // namespace

struct TuiApp::Impl {
  std::unique_ptr<Backend> backend;
  std::string title;
  Terminal terminal;
  LineEditor editor;
  LineEditor edit_editor;

  std::vector<StyledLine> transcript;
  std::string streaming;
  std::string status = "ready  ·  Enter send  ·  Tab complete  ·  /help  ·  Ctrl-O options";
  std::size_t scroll_offset = 0;

  // Options menu state.
  std::vector<Setting> settings;
  std::size_t selected = 0;
  bool options_open = false;
  bool editing = false;

  // Model picker state.
  bool picker_open = false;
  std::vector<std::string> all_picker_items;
  std::vector<std::string> picker_items;
  std::string picker_filter;
  std::size_t picker_selected = 0;
  std::string picker_title;

  std::mutex mutex;
  std::shared_ptr<core::CancellationSource> run_cancel;  // Cancels the active run.
  int esc_count = 0;                                     // Consecutive Escape presses.
  std::string pending_delta;
  std::vector<StyledLine> pending_result;
  bool have_result = false;
  std::atomic<bool> busy{false};
  std::atomic<bool> running{true};
  std::chrono::steady_clock::time_point run_start;
  std::size_t spinner_tick = 0;

  Impl(std::unique_ptr<Backend> b, std::string t) : backend(std::move(b)), title(std::move(t)) {}

  void draw() {
    TuiView view;
    view.title = title + "  |  " + backend->describe();
    view.transcript = transcript;
    view.streaming = streaming;
    if (busy.load()) {
      spinner_tick = (spinner_tick + 1) % 10;
      view.busy_indicator = kSpinnerFrames[spinner_tick];
      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - run_start)
                          .count();
      view.status = std::string(kSpinnerFrames[spinner_tick]) + " running… (" +
                    format_duration(ms) + ")  ·  Esc x2 to cancel";
    } else {
      view.status = status;
    }
    view.input = editor.text();
    view.cursor = editor.cursor();
    view.busy = busy.load();
    view.scroll_offset = scroll_offset;
    view.options_open = options_open;
    view.settings = settings;
    view.selected = selected;
    view.editing = editing;
    view.edit_input = edit_editor.text();
    view.edit_cursor = edit_editor.cursor();
    view.picker_open = picker_open;
    view.picker_items = picker_items;
    view.picker_selected = picker_selected;
    view.picker_title = picker_title;
    view.picker_filter = picker_filter;
    const Terminal::Size size = terminal.size();
    terminal.draw(render_frame(view, size.width, size.height));
  }

  void refresh_settings() {
    settings = backend->settings();
    if (settings.empty()) {
      selected = 0;
    } else if (selected >= settings.size()) {
      selected = settings.size() - 1;
    }
  }

  void open_options() {
    refresh_settings();
    options_open = true;
    editing = false;
  }

  void close_options() {
    options_open = false;
    editing = false;
  }

  void filter_picker() {
    picker_items.clear();
    std::string needle = picker_filter;
    for (char& c : needle) {
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    for (const auto& item : all_picker_items) {
      std::string haystack = item;
      for (char& c : haystack) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
      if (needle.empty() || haystack.find(needle) != std::string::npos) {
        picker_items.push_back(item);
      }
    }
    picker_selected = 0;
  }

  void open_picker() {
    status = "loading models…";
    draw();  // Show the loading hint before the (blocking) fetch.
    auto models = backend->list_provider_models();
    if (models.empty()) {
      status = "no models found (check provider and endpoint)";
      return;
    }
    std::string provider = "openai";
    for (const auto& setting : settings) {
      if (setting.key == "model.provider") {
        provider = setting.value;
      }
    }
    all_picker_items = std::move(models);
    picker_filter.clear();
    filter_picker();
    picker_title = "Model - " + provider;
    picker_open = true;
  }

  void activate_selected() {
    if (settings.empty()) {
      return;
    }
    const Setting& setting = settings.at(selected);
    if (setting.key == "model.name") {
      open_picker();
      return;
    }
    if (setting.cycles()) {
      const std::string next = next_value(setting);
      if (const std::string error = backend->set_setting(setting.key, next); !error.empty()) {
        status = "config error: " + error;
      } else {
        status = setting.label + " = " + next;
      }
      refresh_settings();
      return;
    }
    editing = true;
    edit_editor.set_text(setting.value);
  }

  void apply_edit() {
    if (settings.empty()) {
      editing = false;
      return;
    }
    const Setting& setting = settings.at(selected);
    const std::string value = edit_editor.text();
    if (const std::string error = backend->set_setting(setting.key, value); !error.empty()) {
      status = "config error: " + error;
    } else {
      status = setting.label + " = " + value;
    }
    editing = false;
    refresh_settings();
  }

  void submit(std::string line) {
    editor.add_history(line);
    editor.clear();
    scroll_offset = 0;
    if (line.empty()) {
      return;
    }
    if (line.front() == '/') {
      command(line);
      return;
    }
    if (busy.load()) {
      transcript.emplace_back("(a run is already in progress)", LineStyle::Dim);
      return;
    }

    transcript.emplace_back("> " + line, LineStyle::User);
    streaming.clear();
    {
      std::lock_guard lock(mutex);
      pending_delta.clear();
      pending_result.clear();
      have_result = false;
    }
    busy.store(true);
    esc_count = 0;
    run_start = std::chrono::steady_clock::now();
    auto source = std::make_shared<core::CancellationSource>();
    run_cancel = source;
    const core::CancellationToken token = source->token();

    std::thread([this, line, token] {
      auto lines = backend->run(
          line,
          [this](const std::string& delta) {
            std::lock_guard lock(mutex);
            pending_delta += delta;
          },
          token);
      {
        std::lock_guard lock(mutex);
        pending_result = std::move(lines);
        have_result = true;
      }
      busy.store(false);
    }).detach();
  }

  void command(const std::string& line) {
    std::istringstream stream(line);
    std::string cmd;
    stream >> cmd;
    if (cmd == "/help") {
      transcript.emplace_back("--- Commands ---", LineStyle::Header);
      transcript.emplace_back("  /help              Show this guide", LineStyle::Plain);
      transcript.emplace_back("  /tools             List active agent tools", LineStyle::Plain);
      transcript.emplace_back("  /models            List available models", LineStyle::Plain);
      transcript.emplace_back("  /model [id]        Switch model or open picker", LineStyle::Plain);
      transcript.emplace_back("  /todos             Show current todo list", LineStyle::Plain);
      transcript.emplace_back("  /pinned            Show pinned context messages",
                              LineStyle::Plain);
      transcript.emplace_back("  /sessions [id]     List or resume session (/session new)",
                              LineStyle::Plain);
      transcript.emplace_back("  /status            Show current provider, model, and tools",
                              LineStyle::Plain);
      transcript.emplace_back("  /config, /settings Open options configuration menu",
                              LineStyle::Plain);
      transcript.emplace_back("  /clear             Clear conversation transcript",
                              LineStyle::Plain);
      transcript.emplace_back("  /quit, /exit       Exit freecoder TUI", LineStyle::Plain);
      transcript.emplace_back("--- Shortcuts ---", LineStyle::Header);
      transcript.emplace_back("  Tab                Autocomplete slash commands", LineStyle::Dim);
      transcript.emplace_back("  Ctrl-O             Open options menu", LineStyle::Dim);
      transcript.emplace_back("  Ctrl-S             Save settings (in options)", LineStyle::Dim);
      transcript.emplace_back("  Ctrl-A / Ctrl-E    Jump to start / end of line", LineStyle::Dim);
      transcript.emplace_back("  Ctrl-W / Alt-B/F   Delete word / navigate words", LineStyle::Dim);
      transcript.emplace_back("  Ctrl-K / Ctrl-U    Kill to end / start of line", LineStyle::Dim);
      transcript.emplace_back("  PgUp / PgDn        Scroll transcript history", LineStyle::Dim);
      transcript.emplace_back("  Esc x2             Cancel in-flight agent turn", LineStyle::Dim);
    } else if (cmd == "/tools") {
      append_lines(backend->list_tools());
    } else if (cmd == "/models") {
      append_lines(backend->list_models());
    } else if (cmd == "/model") {
      std::string id;
      stream >> id;
      if (id.empty()) {
        open_picker();
      } else {
        const std::string error = backend->set_setting("model.name", id);
        if (error.empty()) {
          status = "model = " + id;
          transcript.emplace_back("model = " + id, LineStyle::Success);
          refresh_settings();
        } else {
          status = "config error: " + error;
          transcript.emplace_back("config error: " + error, LineStyle::Error);
        }
      }
    } else if (cmd == "/todos") {
      append_lines(backend->list_todos());
    } else if (cmd == "/pinned") {
      append_lines(backend->list_pinned());
    } else if (cmd == "/sessions" || cmd == "/session") {
      std::string id;
      stream >> id;
      if (id.empty()) {
        append_lines(backend->list_sessions());
      } else if (id == "new") {
        const std::string error = backend->select_session("");
        status = error.empty() ? "started fresh session" : error;
        transcript.emplace_back(status, error.empty() ? LineStyle::Success : LineStyle::Error);
      } else {
        const std::string error = backend->select_session(id);
        status = error.empty() ? "session = " + id : error;
        transcript.emplace_back(status, error.empty() ? LineStyle::Success : LineStyle::Error);
      }
    } else if (cmd == "/status") {
      transcript.emplace_back("--- System Status ---", LineStyle::Header);
      transcript.emplace_back("  Engine:   " + backend->describe(), LineStyle::Plain);
      for (const auto& s : backend->settings()) {
        if (s.key == "model.provider" || s.key == "model.name" || s.key == "model.base_url") {
          transcript.emplace_back("  " + s.label + ": " + (s.value.empty() ? "(default)" : s.value),
                                  LineStyle::Plain);
        }
      }
      const auto tools = backend->list_tools();
      transcript.emplace_back("  Tools:    " + std::to_string(tools.size()) + " available",
                              LineStyle::Plain);
    } else if (cmd == "/config" || cmd == "/settings") {
      open_options();
    } else if (cmd == "/clear") {
      transcript.clear();
      scroll_offset = 0;
    } else if (cmd == "/quit" || cmd == "/exit") {
      running.store(false);
    } else {
      transcript.emplace_back("unknown command: " + cmd + "  (try /help)", LineStyle::Error);
    }
  }

  void append_lines(std::vector<std::string> lines) {
    for (auto& line : lines) {
      transcript.emplace_back(std::move(line));
    }
  }

  void drain() {
    std::lock_guard lock(mutex);
    if (!pending_delta.empty()) {
      streaming += pending_delta;
      pending_delta.clear();
    }
    if (have_result) {
      for (auto& line : pending_result) {
        transcript.push_back(std::move(line));
      }
      pending_result.clear();
      have_result = false;
      streaming.clear();
    }
  }

  void handle_options_key(const Key& key) {
    switch (key.type) {
      case KeyType::Escape:
      case KeyType::CtrlO:
        close_options();
        return;
      case KeyType::CtrlS: {
        const std::string error = backend->save_settings();
        status = error.empty() ? "settings saved" : "save failed: " + error;
        return;
      }
      case KeyType::Up:
        if (selected > 0) {
          --selected;
        }
        return;
      case KeyType::Down:
        if (!settings.empty() && selected + 1 < settings.size()) {
          ++selected;
        }
        return;
      case KeyType::Left:
        if (!settings.empty()) {
          const Setting& setting = settings.at(selected);
          if (setting.cycles()) {
            const std::string prev = prev_value(setting);
            if (const std::string error = backend->set_setting(setting.key, prev); !error.empty()) {
              status = "config error: " + error;
            } else {
              status = setting.label + " = " + prev;
            }
            refresh_settings();
          }
        }
        return;
      case KeyType::Right:
        if (!settings.empty()) {
          const Setting& setting = settings.at(selected);
          if (setting.cycles()) {
            const std::string next = next_value(setting);
            if (const std::string error = backend->set_setting(setting.key, next); !error.empty()) {
              status = "config error: " + error;
            } else {
              status = setting.label + " = " + next;
            }
            refresh_settings();
          }
        }
        return;
      case KeyType::Enter:
        activate_selected();
        return;
      case KeyType::CtrlC:
        running.store(false);
        return;
      default:
        return;
    }
  }

  void handle_picker_key(const Key& key) {
    switch (key.type) {
      case KeyType::Escape:
        if (!picker_filter.empty()) {
          picker_filter.clear();
          filter_picker();
        } else {
          picker_open = false;
          picker_items.clear();
          all_picker_items.clear();
        }
        return;
      case KeyType::Char:
        picker_filter.push_back(key.ch);
        filter_picker();
        return;
      case KeyType::Backspace:
        if (!picker_filter.empty()) {
          picker_filter.pop_back();
          filter_picker();
        }
        return;
      case KeyType::Up:
        if (picker_selected > 0) {
          --picker_selected;
        }
        return;
      case KeyType::Down:
        if (!picker_items.empty() && picker_selected + 1 < picker_items.size()) {
          ++picker_selected;
        }
        return;
      case KeyType::PageUp:
        picker_selected = picker_selected > 5 ? picker_selected - 5 : 0;
        return;
      case KeyType::PageDown:
        if (!picker_items.empty()) {
          picker_selected = std::min(picker_selected + 5, picker_items.size() - 1);
        }
        return;
      case KeyType::Enter: {
        if (picker_items.empty()) {
          return;
        }
        const std::string chosen = picker_items.at(picker_selected);
        if (const std::string error = backend->set_setting("model.name", chosen); !error.empty()) {
          status = "config error: " + error;
        } else {
          status = "model = " + chosen;
        }
        picker_open = false;
        picker_items.clear();
        all_picker_items.clear();
        picker_filter.clear();
        refresh_settings();
        return;
      }
      case KeyType::CtrlC:
        running.store(false);
        return;
      default:
        return;
    }
  }

  /// Handle an Escape press in normal mode: a second consecutive press cancels
  /// the running generation, if any.
  void handle_escape() {
    ++esc_count;
    if (esc_count < 2) {
      status = busy.load() ? "press Esc again to cancel" : "ready";
      return;
    }
    esc_count = 0;
    if (!busy.load()) {
      status = "ready";
      return;
    }
    if (run_cancel) {
      run_cancel->cancel();
      status = "cancelling…";
    }
  }

  void handle_edit_key(const Key& key) {
    if (key.type != KeyType::Escape) {
      esc_count = 0;
    }
    switch (key.type) {
      case KeyType::Enter:
        apply_edit();
        break;
      case KeyType::Escape:
        // Leave edit mode; a second Escape (handled in normal mode) cancels.
        editing = false;
        break;
      case KeyType::Char:
        edit_editor.insert(key.ch);
        break;
      case KeyType::Backspace:
        edit_editor.backspace();
        break;
      case KeyType::Delete:
        edit_editor.delete_forward();
        break;
      case KeyType::Left:
        edit_editor.move_left();
        break;
      case KeyType::Right:
        edit_editor.move_right();
        break;
      case KeyType::Home:
      case KeyType::CtrlA:
        edit_editor.move_home();
        break;
      case KeyType::End:
      case KeyType::CtrlE:
        edit_editor.move_end();
        break;
      case KeyType::WordLeft:
        edit_editor.move_word_left();
        break;
      case KeyType::WordRight:
        edit_editor.move_word_right();
        break;
      case KeyType::CtrlW:
        edit_editor.delete_word_back();
        break;
      case KeyType::DeleteWordForward:
        edit_editor.delete_word_forward();
        break;
      case KeyType::CtrlK:
        edit_editor.kill_to_end();
        break;
      case KeyType::CtrlU:
        edit_editor.kill_to_start();
        break;
      case KeyType::CtrlC:
        running.store(false);
        break;
      default:
        break;
    }
  }

  void handle_tab_completion() {
    const std::string text = editor.text();
    if (text.empty() || text.front() != '/') {
      return;
    }
    if (text.find(' ') != std::string::npos) {
      return;
    }
    static const std::vector<std::string> kCommands = {
        "/clear", "/config",  "/exit",     "/help",     "/model",  "/models", "/pinned",
        "/quit",  "/session", "/sessions", "/settings", "/status", "/todos",  "/tools"};
    std::vector<std::string> matches;
    for (const auto& cmd : kCommands) {
      if (cmd.starts_with(text)) {
        matches.push_back(cmd);
      }
    }
    if (matches.empty()) {
      status = "no matching command";
      return;
    }
    if (matches.size() == 1) {
      editor.set_text(matches.front() + " ");
      return;
    }
    std::string common = matches.front();
    for (std::size_t i = 1; i < matches.size(); ++i) {
      std::size_t j = 0;
      while (j < common.size() && j < matches[i].size() && common[j] == matches[i][j]) {
        ++j;
      }
      common.resize(j);
    }
    if (common.size() > text.size()) {
      editor.set_text(common);
    }
    std::string hint = "matches:";
    for (const auto& m : matches) {
      hint += " " + m;
    }
    status = hint;
  }

  void handle_key(const Key& key) {
    if (picker_open) {
      handle_picker_key(key);
      return;
    }
    if (editing) {
      handle_edit_key(key);
      return;
    }
    if (options_open) {
      handle_options_key(key);
      return;
    }
    if (key.type != KeyType::Escape) {
      esc_count = 0;
    }
    switch (key.type) {
      case KeyType::Escape:
        handle_escape();
        break;
      case KeyType::CtrlC:
        running.store(false);
        break;
      case KeyType::CtrlO:
        open_options();
        break;
      case KeyType::CtrlD:
        if (editor.text().empty()) {
          running.store(false);
        }
        break;
      case KeyType::Enter:
        submit(editor.text());
        break;
      case KeyType::Tab:
        handle_tab_completion();
        break;
      case KeyType::Char:
        scroll_offset = 0;
        editor.insert(key.ch);
        break;
      case KeyType::Backspace:
        editor.backspace();
        break;
      case KeyType::Delete:
        editor.delete_forward();
        break;
      case KeyType::Left:
        editor.move_left();
        break;
      case KeyType::Right:
        editor.move_right();
        break;
      case KeyType::Home:
      case KeyType::CtrlA:
        editor.move_home();
        break;
      case KeyType::End:
      case KeyType::CtrlE:
        if (scroll_offset > 0 && editor.cursor() == editor.text().size()) {
          scroll_offset = 0;
        } else {
          editor.move_end();
        }
        break;
      case KeyType::WordLeft:
        editor.move_word_left();
        break;
      case KeyType::WordRight:
        editor.move_word_right();
        break;
      case KeyType::CtrlW:
        editor.delete_word_back();
        break;
      case KeyType::DeleteWordForward:
        editor.delete_word_forward();
        break;
      case KeyType::CtrlK:
        editor.kill_to_end();
        break;
      case KeyType::CtrlU:
        editor.kill_to_start();
        break;
      case KeyType::CtrlL:
        terminal.write("\x1b[2J");
        draw();
        break;
      case KeyType::PageUp: {
        const int step = std::max(1, terminal.size().height - 4);
        scroll_offset += static_cast<std::size_t>(step);
        break;
      }
      case KeyType::PageDown: {
        const int step = std::max(1, terminal.size().height - 4);
        if (scroll_offset > static_cast<std::size_t>(step)) {
          scroll_offset -= static_cast<std::size_t>(step);
        } else {
          scroll_offset = 0;
        }
        break;
      }
      case KeyType::Up:
        editor.history_prev();
        break;
      case KeyType::Down:
        editor.history_next();
        break;
      default:
        break;
    }
  }
};

TuiApp::TuiApp(std::unique_ptr<Backend> backend, std::string title)
    : impl_(std::make_unique<Impl>(std::move(backend), std::move(title))) {}

TuiApp::~TuiApp() = default;

int TuiApp::run() {
  if (!impl_->terminal.open()) {
    std::cerr << "the TUI requires an interactive terminal "
                 "(stdin and stdout must be a TTY)\n";
    return 1;
  }

  impl_->transcript.push_back("freecoder TUI — " + impl_->backend->describe());
  impl_->transcript.push_back(
      "Type a prompt and press Enter. /help for commands; Ctrl-O for options.");

  while (impl_->running.load()) {
    impl_->draw();
    const Key key = impl_->terminal.read_key(50);
    if (key.type != KeyType::None) {
      impl_->handle_key(key);
    }
    impl_->drain();
  }

  impl_->terminal.close();
  return 0;
}

}  // namespace freecoder::tui
