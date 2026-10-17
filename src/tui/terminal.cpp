#include "freecoder/tui/terminal.hpp"

#include <cctype>
#include <string>
#include <utility>

#if !defined(_WIN32)
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace freecoder::tui {

struct Terminal::Impl {
  int in_fd = 0;
  int out_fd = 1;
  bool opened = false;
#if !defined(_WIN32)
  termios original{};
  bool have_original = false;
#endif
};

Terminal::Terminal() : impl_(std::make_unique<Impl>()) {}

Terminal::~Terminal() {
  close();
}

bool Terminal::open() {
#if defined(_WIN32)
  return false;
#else
  if (impl_->opened) {
    return true;
  }
  if (::isatty(impl_->in_fd) == 0 || ::isatty(impl_->out_fd) == 0) {
    return false;
  }
  if (::tcgetattr(impl_->in_fd, &impl_->original) != 0) {
    return false;
  }
  impl_->have_original = true;

  termios raw = impl_->original;
  raw.c_lflag &= static_cast<tcflag_t>(~(ECHO | ICANON | ISIG | IEXTEN));
  raw.c_iflag &= static_cast<tcflag_t>(~(IXON | ICRNL | BRKINT | INPCK | ISTRIP));
  raw.c_cflag |= CS8;
  raw.c_cc[VMIN] = 0;
  raw.c_cc[VTIME] = 0;
  if (::tcsetattr(impl_->in_fd, TCSAFLUSH, &raw) != 0) {
    return false;
  }
  impl_->opened = true;
  write("\x1b[?1049h\x1b[2J\x1b[H");  // alternate screen, clear, home
  return true;
#endif
}

void Terminal::close() {
#if !defined(_WIN32)
  if (!impl_->opened) {
    return;
  }
  write("\x1b[?1049l");  // leave alternate screen
  if (impl_->have_original) {
    ::tcsetattr(impl_->in_fd, TCSAFLUSH, &impl_->original);
  }
  impl_->opened = false;
#endif
}

bool Terminal::is_open() const noexcept {
  return impl_->opened;
}

Terminal::Size Terminal::size() const {
#if defined(_WIN32)
  return {};
#else
  winsize ws{};
  if (::ioctl(impl_->out_fd, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
    return {static_cast<int>(ws.ws_col), static_cast<int>(ws.ws_row)};
  }
  return {};
#endif
}

Key Terminal::read_key(int timeout_ms) {
#if defined(_WIN32)
  (void)timeout_ms;
  return {KeyType::None, 0};
#else
  pollfd pfd{impl_->in_fd, POLLIN, 0};
  if (::poll(&pfd, 1, timeout_ms) <= 0) {
    return {KeyType::None, 0};
  }
  char c = 0;
  if (::read(impl_->in_fd, &c, 1) != 1) {
    return {KeyType::None, 0};
  }
  if (c != 0x1b) {
    return decode_key(std::string_view(&c, 1));
  }

  std::string seq = "\x1b";
  while (seq.size() < 8) {
    pollfd next{impl_->in_fd, POLLIN, 0};
    if (::poll(&next, 1, 5) <= 0) {
      break;
    }
    char n = 0;
    if (::read(impl_->in_fd, &n, 1) != 1) {
      break;
    }
    seq.push_back(n);
    if (seq.size() >= 3 &&
        (std::isalpha(static_cast<unsigned char>(seq.back())) != 0 || seq.back() == '~')) {
      break;
    }
  }
  return decode_key(seq);
#endif
}

void Terminal::write(std::string_view data) {
  std::size_t sent = 0;
  while (sent < data.size()) {
#if defined(_WIN32)
    break;
#else
    const ssize_t n = ::write(impl_->out_fd, data.data() + sent, data.size() - sent);
    if (n <= 0) {
      break;
    }
    sent += static_cast<std::size_t>(n);
#endif
  }
}

void Terminal::draw(const Frame& frame) {
  const auto color_for = [](LineStyle style) -> const char* {
    switch (style) {
      case LineStyle::Added:
        return "\x1b[32m";
      case LineStyle::Removed:
        return "\x1b[31m";
      case LineStyle::Dim:
        return "\x1b[2m";
      case LineStyle::Header:
        return "\x1b[1m";
      case LineStyle::User:
        return "\x1b[1;36m";
      case LineStyle::Assistant:
        return "\x1b[36m";
      case LineStyle::Tool:
        return "\x1b[33m";
      case LineStyle::Error:
        return "\x1b[1;31m";
      case LineStyle::Success:
        return "\x1b[1;32m";
      case LineStyle::Highlight:
        return "\x1b[1;37m";
      case LineStyle::Plain:
      default:
        return "";
    }
  };
  std::string out = "\x1b[H";
  for (std::size_t i = 0; i < frame.lines.size(); ++i) {
    const LineStyle style = i < frame.styles.size() ? frame.styles[i] : LineStyle::Plain;
    const char* color = color_for(style);
    if (color[0] != '\0') {
      out += color;
    }
    out += frame.lines[i];
    if (color[0] != '\0') {
      out += "\x1b[0m";
    }
    out += "\x1b[K";
    if (i + 1 < frame.lines.size()) {
      out += "\r\n";
    }
  }
  out += "\x1b[" + std::to_string(frame.cursor_row + 1) + ";" +
         std::to_string(frame.cursor_col + 1) + "H";
  write(out);
}

}  // namespace freecoder::tui