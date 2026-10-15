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
#include "freecoder/tui/terminal.hpp"

namespace freecoder::tui {

struct TuiApp::Impl {
  std::unique_ptr<Backend> backend;
  std::string title;
  Terminal terminal;
  LineEditor editor;

  std::vector<std::string> transcript;
  std::string streaming;
  std::string status = "ready";

  std::mutex mutex;
  std::string pending_delta;
  std::vector<std::string> pending_result;
  bool have_result = false;
  std::atomic<bool> busy{false};
  std::atomic<bool> running{true};

  Impl(std::unique_ptr<Backend> b, std::string t) : backend(std::move(b)), title(std::move(t)) {}

  void draw() {
    TuiView view;
    view.title = title;
    view.transcript = transcript;
    view.streaming = streaming;
    view.status = busy.load() ? "running…  (Ctrl-C to quit)"
                              : "ready  ·  Enter send  ·  /help  ·  Ctrl-C quit";
    view.input = editor.text();
    view.cursor = editor.cursor();
    view.busy = busy.load();
    const Terminal::Size size = terminal.size();
    terminal.draw(render_frame(view, size.width, size.height));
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

    std::thread([this, line] {
      auto lines = backend->run(line, [this](const std::string& delta) {
        std::lock_guard lock(mutex);
        pending_delta += delta;
      });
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
      transcript.push_back("commands: /help /tools /models /clear /quit");
    } else if (cmd == "/tools") {
      for (auto& entry : backend->list_tools()) {
        transcript.push_back(entry);
      }
    } else if (cmd == "/models") {
      for (auto& entry : backend->list_models()) {
        transcript.push_back(entry);
      }
    } else if (cmd == "/clear") {
      transcript.clear();
    } else if (cmd == "/quit" || cmd == "/exit") {
      running.store(false);
    } else {
      transcript.push_back("unknown command: " + cmd + "  (try /help)");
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

  void handle_key(const Key& key) {
    switch (key.type) {
      case KeyType::CtrlC:
        running.store(false);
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
  impl_->transcript.push_back("Type a prompt and press Enter. /help for commands; Ctrl-C quits.");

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