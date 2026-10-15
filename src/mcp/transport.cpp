#include "freecoder/mcp/transport.hpp"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "freecoder/core/log.hpp"

namespace freecoder::mcp {

// --- stdio -------------------------------------------------------------------

struct StdioTransport::Impl {
#if !defined(_WIN32)
  pid_t pid = -1;
  int in_fd = -1;   // parent writes here (child stdin)
  int out_fd = -1;  // parent reads here (child stdout)
  std::string buffer;
  std::mutex write_mutex;

  ~Impl() { close_process(); }

  void close_process() {
    if (in_fd >= 0) {
      ::close(in_fd);
      in_fd = -1;
    }
    if (out_fd >= 0) {
      ::close(out_fd);
      out_fd = -1;
    }
    if (pid > 0) {
      ::kill(pid, SIGTERM);
      int status = 0;
      ::waitpid(pid, &status, 0);
      pid = -1;
    }
  }

  [[nodiscard]] bool write_message(const nlohmann::json& message) {
    std::lock_guard lock(write_mutex);
    if (in_fd < 0) {
      return false;
    }
    const std::string line = message.dump() + "\n";
    std::size_t sent = 0;
    while (sent < line.size()) {
      const ssize_t n = ::write(in_fd, line.data() + sent, line.size() - sent);
      if (n <= 0) {
        if (n < 0 && errno == EINTR) {
          continue;
        }
        return false;
      }
      sent += static_cast<std::size_t>(n);
    }
    return true;
  }

  /// Read one newline-delimited message. Returns false on EOF.
  [[nodiscard]] bool read_message(nlohmann::json& out) {
    for (;;) {
      const auto nl = buffer.find('\n');
      if (nl != std::string::npos) {
        std::string line = buffer.substr(0, nl);
        buffer.erase(0, nl + 1);
        if (!line.empty() && line.back() == '\r') {
          line.pop_back();
        }
        if (line.empty()) {
          continue;
        }
        try {
          out = nlohmann::json::parse(line);
          return true;
        } catch (const nlohmann::json::exception&) {
          continue;  // skip non-JSON noise on stdout
        }
      }
      char chunk[4096];
      const ssize_t n = ::read(out_fd, chunk, sizeof(chunk));
      if (n <= 0) {
        if (n < 0 && errno == EINTR) {
          continue;
        }
        return false;
      }
      buffer.append(chunk, static_cast<std::size_t>(n));
    }
  }
#endif
};

StdioTransport::StdioTransport(std::vector<std::string> command) : impl_(std::make_unique<Impl>()) {
#if defined(_WIN32)
  (void)command;
#else
  std::signal(SIGPIPE, SIG_IGN);
  if (command.empty()) {
    return;
  }

  int in_pipe[2] = {-1, -1};
  int out_pipe[2] = {-1, -1};
  if (::pipe(in_pipe) != 0 || ::pipe(out_pipe) != 0) {
    return;
  }

  std::vector<char*> argv;
  argv.reserve(command.size() + 1);
  for (auto& part : command) {
    argv.push_back(part.data());
  }
  argv.push_back(nullptr);

  const pid_t pid = ::fork();
  if (pid == 0) {
    ::dup2(in_pipe[0], STDIN_FILENO);
    ::dup2(out_pipe[1], STDOUT_FILENO);
    ::close(in_pipe[0]);
    ::close(in_pipe[1]);
    ::close(out_pipe[0]);
    ::close(out_pipe[1]);
    ::execvp(argv[0], argv.data());
    ::_exit(127);
  }
  if (pid < 0) {
    ::close(in_pipe[0]);
    ::close(in_pipe[1]);
    ::close(out_pipe[0]);
    ::close(out_pipe[1]);
    return;
  }

  ::close(in_pipe[0]);
  ::close(out_pipe[1]);
  impl_->pid = pid;
  impl_->in_fd = in_pipe[1];
  impl_->out_fd = out_pipe[0];
#endif
}

StdioTransport::~StdioTransport() = default;

core::Result<nlohmann::json> StdioTransport::request(const nlohmann::json& message) {
#if defined(_WIN32)
  return core::fail(core::ErrorCode::Unavailable, "stdio MCP requires POSIX");
#else
  if (impl_->in_fd < 0 || impl_->out_fd < 0) {
    return core::fail(core::ErrorCode::Unavailable, "MCP stdio server failed to start");
  }
  if (!impl_->write_message(message)) {
    return core::fail(core::ErrorCode::Unavailable, "failed to write to MCP server");
  }
  const auto id = message.value("id", nlohmann::json());
  for (;;) {
    nlohmann::json received;
    if (!impl_->read_message(received)) {
      return core::fail(core::ErrorCode::Unavailable, "MCP server closed the connection");
    }
    if (!received.contains("id")) {
      continue;  // notification
    }
    if (received.at("id") == id) {
      return received;
    }
  }
#endif
}

core::Status StdioTransport::notify(const nlohmann::json& message) {
#if defined(_WIN32)
  return core::fail(core::ErrorCode::Unavailable, "stdio MCP requires POSIX");
#else
  if (impl_->in_fd < 0 || !impl_->write_message(message)) {
    return core::fail(core::ErrorCode::Unavailable, "failed to write to MCP server");
  }
  return {};
#endif
}

void StdioTransport::close() {
#if !defined(_WIN32)
  impl_->close_process();
#endif
}

// --- Streamable HTTP ---------------------------------------------------------

struct HttpTransport::Impl {
  std::string endpoint;
  agent::HttpClient* http = nullptr;
  std::string protocol_version;
  std::string session_id;
  std::mutex mutex;

  [[nodiscard]] core::Result<nlohmann::json> post(const nlohmann::json& message,
                                                  bool expect_response) {
    agent::HttpRequest request;
    request.method = "POST";
    request.url = endpoint;
    request.headers.push_back({"Content-Type", "application/json"});
    request.headers.push_back({"Accept", "application/json, text/event-stream"});
    request.headers.push_back({"MCP-Protocol-Version", protocol_version});
    if (!session_id.empty()) {
      request.headers.push_back({"Mcp-Session-Id", session_id});
    }
    request.body = message.dump();

    auto response = http->perform(request, {});
    if (!response) {
      return std::unexpected(response.error());
    }
    const std::string new_session = response->header("mcp-session-id");
    if (!new_session.empty()) {
      session_id = new_session;
    }
    if (!expect_response) {
      if (response->status >= 400) {
        return core::fail(core::ErrorCode::Unavailable,
                          "MCP notification rejected: HTTP " + std::to_string(response->status));
      }
      return nlohmann::json::object();
    }
    if (!response->ok()) {
      return core::fail(
          core::ErrorCode::Unavailable,
          "MCP request failed: HTTP " + std::to_string(response->status) + " " + response->body);
    }

    const std::string content_type = response->header("content-type");
    if (content_type.find("text/event-stream") != std::string::npos) {
      // Parse SSE frames and return the first JSON-RPC message.
      std::string_view body = response->body;
      std::size_t pos = 0;
      while (pos < body.size()) {
        const auto nl = body.find('\n', pos);
        const auto end = nl == std::string_view::npos ? body.size() : nl;
        std::string line(body.substr(pos, end - pos));
        pos = nl == std::string_view::npos ? body.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') {
          line.pop_back();
        }
        if (!line.starts_with("data:")) {
          continue;
        }
        std::string payload = line.substr(5);
        while (!payload.empty() && payload.front() == ' ') {
          payload.erase(payload.begin());
        }
        try {
          return nlohmann::json::parse(payload);
        } catch (const nlohmann::json::exception&) {
          continue;
        }
      }
      return core::fail(core::ErrorCode::Internal, "empty MCP event stream");
    }

    try {
      return nlohmann::json::parse(response->body);
    } catch (const nlohmann::json::exception& e) {
      return core::fail(core::ErrorCode::Internal,
                        std::string("invalid MCP response: ") + e.what());
    }
  }
};

HttpTransport::HttpTransport(std::string endpoint, agent::HttpClient& http,
                             std::string protocol_version)
    : impl_(std::make_unique<Impl>()) {
  impl_->endpoint = std::move(endpoint);
  impl_->http = &http;
  impl_->protocol_version = std::move(protocol_version);
}

HttpTransport::~HttpTransport() = default;

core::Result<nlohmann::json> HttpTransport::request(const nlohmann::json& message) {
  std::lock_guard lock(impl_->mutex);
  return impl_->post(message, true);
}

core::Status HttpTransport::notify(const nlohmann::json& message) {
  std::lock_guard lock(impl_->mutex);
  auto result = impl_->post(message, false);
  if (!result) {
    return std::unexpected(result.error());
  }
  return {};
}

void HttpTransport::close() {}

}  // namespace freecoder::mcp