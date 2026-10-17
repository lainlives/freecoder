#include "freecoder/tui/app.hpp"

#include <atomic>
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

struct TuiApp::Impl {
  std::unique_ptr<Backend> backend;
  std::string title;
  Terminal terminal;
  LineEditor editor;
  LineEditor edit_editor;

  std::vector<StyledLine> transcript;
  std::string streaming;
  std::string status = "ready";

  // Options menu state.
  std::vector<Setting> settings;
  std::size_t selected = 0;
  bool options_open = false;
  bool editing = false;

  // Model picker state.
  bool picker_open = false;
  std::vector<std::string> picker_items;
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

  Impl(std::unique_ptr<Backend> b, std::string t) : backend(std::move(b)), title(std::move(t)) {}

  void draw() {
    TuiView view;
    view.title = title + "  |  " + backend->describe();
    view.transcript = transcript;
    view.streaming = streaming;
    view.status = busy.load() ? "running…  (Ctrl-C to quit)"
                              : "ready  ·  Enter send  ·  /help  ·  Ctrl-O options";
    view.input = editor.text();
    view.cursor = editor.cursor();
    view.busy = busy.load();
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
    picker_items = std::move(models);
    picker_selected = 0;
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
    if (line.empty()) {
      return;
    }
    if (line.front() == '/') {
      command(line);
      return;
    }
    if (busy.load()) {
      transcript.push_back("(a run is already in progress)");
      return;
    }

    transcript.push_back("> " + line);
    streaming.clear();
    {
      std::lock_guard lock(mutex);
      pending_delta.clear();
      pending_result.clear();
      have_result = false;
    }
    busy.store(true);
    esc_count = 0;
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
      transcript.push_back(
          "commands: /help /tools /models /todos /sessions /config /clear /quit  (Esc x2 to "
          "cancel)");
    } else if (cmd == "/tools") {
      append_lines(backend->list_tools());
    } else if (cmd == "/models") {
      append_lines(backend->list_models());
    } else if (cmd == "/todos") {
      append_lines(backend->list_todos());
    } else if (cmd == "/sessions") {
      std::string id;
      stream >> id;
      if (id.empty()) {
        append_lines(backend->list_sessions());
      } else {
        const std::string error = backend->select_session(id);
        status = error.empty() ? "session = " + id : error;
      }
    } else if (cmd == "/config" || cmd == "/settings") {
      open_options();
    } else if (cmd == "/clear") {
      transcript.clear();
    } else if (cmd == "/quit" || cmd == "/exit") {
      running.store(false);
    } else {
      transcript.push_back("unknown command: " + cmd + "  (try /help)");
    }
  }

  void append_lines(std::vector<std::string> lines) {
    for (auto& line : lines) {
      transcript.push_back(std::move(line));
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
        picker_open = false;
        picker_items.clear();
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
      case KeyType::Enter: {
        const std::string chosen = picker_items.at(picker_selected);
        if (const std::string error = backend->set_setting("model.name", chosen); !error.empty()) {
          status = "config error: " + error;
        } else {
          status = "model = " + chosen;
        }
        picker_open = false;
        picker_items.clear();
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
        edit_editor.move_home();
        break;
      case KeyType::End:
        edit_editor.move_end();
        break;
      case KeyType::CtrlC:
        running.store(false);
        break;
      default:
        break;
    }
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
      case KeyType::Char:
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
        editor.move_home();
        break;
      case KeyType::End:
        editor.move_end();
        break;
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
