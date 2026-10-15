#include "freecoder/server/http.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "freecoder/core/log.hpp"
#include "freecoder/core/scheduler.hpp"

#if !defined(_WIN32)
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace freecoder::server {
namespace {

[[nodiscard]] std::string to_lower(std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (char ch : value) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  }
  return out;
}

[[nodiscard]] std::string trim(std::string_view value) {
  const auto first = value.find_first_not_of(" \t");
  if (first == std::string_view::npos) {
    return {};
  }
  const auto last = value.find_last_not_of(" \t");
  return std::string(value.substr(first, last - first + 1));
}

[[nodiscard]] std::string url_decode(std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '%' && i + 2 < value.size()) {
      const auto hex = value.substr(i + 1, 2);
      try {
        out.push_back(static_cast<char>(std::stoi(std::string(hex), nullptr, 16)));
        i += 2;
      } catch (const std::exception&) {
        out.push_back(value[i]);
      }
    } else if (value[i] == '+') {
      out.push_back(' ');
    } else {
      out.push_back(value[i]);
    }
  }
  return out;
}

[[nodiscard]] std::vector<std::string> split_path(std::string_view path) {
  std::vector<std::string> segments;
  std::size_t start = 0;
  while (start < path.size()) {
    if (path[start] == '/') {
      ++start;
      continue;
    }
    const auto next = path.find('/', start);
    const auto end = next == std::string_view::npos ? path.size() : next;
    segments.push_back(url_decode(path.substr(start, end - start)));
    start = end;
  }
  return segments;
}

/// Length-independent comparison to avoid leaking token contents via timing.
[[nodiscard]] bool constant_time_equals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) {
    return false;
  }
  unsigned char diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    diff = static_cast<unsigned char>(
        diff | (static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i])));
  }
  return diff == 0;
}

[[nodiscard]] std::string status_text(int status) {
  switch (status) {
    case 200:
      return "OK";
    case 201:
      return "Created";
    case 202:
      return "Accepted";
    case 204:
      return "No Content";
    case 400:
      return "Bad Request";
    case 401:
      return "Unauthorized";
    case 403:
      return "Forbidden";
    case 404:
      return "Not Found";
    case 405:
      return "Method Not Allowed";
    case 500:
      return "Internal Server Error";
    case 503:
      return "Service Unavailable";
    default:
      return "Status";
  }
}

#if !defined(_WIN32)

[[nodiscard]] bool send_all(int fd, std::string_view data) {
  std::size_t sent = 0;
  while (sent < data.size()) {
    const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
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

class SocketStream final : public Stream {
 public:
  explicit SocketStream(int fd) : fd_(fd) {}

  bool write(std::string_view data) override { return send_all(fd_, data); }

 private:
  int fd_;
};

#endif  // !_WIN32

}  // namespace

// --- Request / Response ------------------------------------------------------

std::string Request::header(std::string_view name) const {
  const std::string wanted = to_lower(name);
  for (const auto& entry : headers) {
    if (to_lower(entry.name) == wanted) {
      return entry.value;
    }
  }
  return {};
}

std::unordered_map<std::string, std::string> Request::query_params() const {
  std::unordered_map<std::string, std::string> result;
  std::size_t start = 0;
  while (start < query.size()) {
    const auto amp = query.find('&', start);
    const auto end = amp == std::string::npos ? query.size() : amp;
    const std::string_view pair(query.data() + start, end - start);
    const auto eq = pair.find('=');
    if (eq == std::string_view::npos) {
      result[url_decode(pair)] = "";
    } else {
      result[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
    }
    start = end + 1;
  }
  return result;
}

core::Result<nlohmann::json> Request::json() const {
  if (body.empty()) {
    return nlohmann::json::object();
  }
  try {
    return nlohmann::json::parse(body);
  } catch (const nlohmann::json::exception& e) {
    return core::fail(core::ErrorCode::InvalidArgument,
                      std::string("invalid JSON body: ") + e.what());
  }
}

Response Response::json(int status, const nlohmann::json& value) {
  Response response;
  response.status = status;
  response.headers.push_back({"Content-Type", "application/json"});
  response.body = value.dump();
  return response;
}

Response Response::text(int status, std::string body) {
  Response response;
  response.status = status;
  response.headers.push_back({"Content-Type", "text/plain; charset=utf-8"});
  response.body = std::move(body);
  return response;
}

Response Response::error(int status, std::string message) {
  return Response::json(status, {{"error", std::move(message)}});
}

// --- Router ------------------------------------------------------------------

void Router::add(std::string method, std::string pattern, Handler handler) {
  Route route;
  route.method = std::move(method);
  route.segments = split_path(pattern);
  route.handler = std::move(handler);
  routes_.push_back(std::move(route));
}

void Router::get(std::string pattern, Handler handler) {
  add("GET", std::move(pattern), std::move(handler));
}

void Router::post(std::string pattern, Handler handler) {
  add("POST", std::move(pattern), std::move(handler));
}

Response Router::dispatch(Request& request) const {
  bool path_matched = false;
  for (const auto& route : routes_) {
    if (route.segments.size() != split_path(request.path).size()) {
      continue;
    }
    std::unordered_map<std::string, std::string> params;
    bool matched = true;
    const auto request_segments = split_path(request.path);
    for (std::size_t i = 0; i < route.segments.size(); ++i) {
      const std::string& segment = route.segments[i];
      if (!segment.empty() && segment.front() == ':') {
        params[segment.substr(1)] = request_segments[i];
      } else if (segment != request_segments[i]) {
        matched = false;
        break;
      }
    }
    if (!matched) {
      continue;
    }
    path_matched = true;
    if (route.method != request.method) {
      continue;
    }
    request.params = std::move(params);
    return route.handler(request);
  }
  if (path_matched) {
    return Response::error(405, "method not allowed");
  }
  return Response::error(404, "not found");
}

// --- HttpServer --------------------------------------------------------------

struct HttpServer::Impl {
  ServerOptions options;
  Router router;
  std::atomic<bool> running{false};
  std::uint16_t port = 0;
  int listen_fd = -1;
  std::thread accept_thread;
  std::unique_ptr<core::Scheduler> workers;

#if !defined(_WIN32)
  void handle_connection(int fd) {
    std::string buffer;
    char chunk[8192];

    // Read request headers.
    auto header_end = std::string::npos;
    while ((header_end = buffer.find("\r\n\r\n")) == std::string::npos) {
      const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
      if (n <= 0) {
        ::close(fd);
        return;
      }
      buffer.append(chunk, static_cast<std::size_t>(n));
      if (buffer.size() > options.max_body_bytes + 65536) {
        (void)send_all(fd, "HTTP/1.1 413 Payload Too Large\r\nConnection: close\r\n\r\n");
        ::close(fd);
        return;
      }
    }

    Request request;
    const std::string head = buffer.substr(0, header_end);
    const std::string remainder = buffer.substr(header_end + 4);

    // Request line.
    const auto line_end = head.find("\r\n");
    const std::string request_line = head.substr(0, line_end);
    {
      const auto sp1 = request_line.find(' ');
      const auto sp2 = request_line.find(' ', sp1 + 1);
      request.method = request_line.substr(0, sp1);
      const std::string target = request_line.substr(sp1 + 1, sp2 - sp1 - 1);
      const auto q = target.find('?');
      request.path = q == std::string::npos ? target : target.substr(0, q);
      request.query = q == std::string::npos ? "" : target.substr(q + 1);
    }

    // Headers.
    std::size_t cursor = line_end == std::string::npos ? head.size() : line_end + 2;
    while (cursor < head.size()) {
      const auto nl = head.find("\r\n", cursor);
      const std::string line = head.substr(cursor, nl - cursor);
      cursor = nl == std::string::npos ? head.size() : nl + 2;
      if (line.empty()) {
        break;
      }
      const auto colon = line.find(':');
      if (colon == std::string::npos) {
        continue;
      }
      request.headers.push_back(Header{trim(line.substr(0, colon)), trim(line.substr(colon + 1))});
    }

    // Authentication: everything except the health probe requires the bearer
    // token when one is configured.
    if (!options.auth_token.empty() && request.path != "/health") {
      const std::string expected = "Bearer " + options.auth_token;
      if (!constant_time_equals(request.header("authorization"), expected)) {
        const std::string body = "{\"error\":\"unauthorized\"}";
        (void)send_all(fd,
                       "HTTP/1.1 401 Unauthorized\r\n"
                       "Content-Type: application/json\r\n"
                       "WWW-Authenticate: Bearer\r\n"
                       "Connection: close\r\n"
                       "Content-Length: " +
                           std::to_string(body.size()) + "\r\n\r\n" + body);
        ::close(fd);
        return;
      }
    }

    // Body.
    std::size_t content_length = 0;
    if (const std::string value = request.header("content-length"); !value.empty()) {
      try {
        content_length = static_cast<std::size_t>(std::stoul(value));
      } catch (const std::exception&) {
        content_length = 0;
      }
    }
    if (content_length > options.max_body_bytes) {
      (void)send_all(fd, "HTTP/1.1 413 Payload Too Large\r\nConnection: close\r\n\r\n");
      ::close(fd);
      return;
    }
    request.body = remainder;
    while (request.body.size() < content_length) {
      const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
      if (n <= 0) {
        break;
      }
      request.body.append(chunk, static_cast<std::size_t>(n));
    }
    if (request.body.size() > content_length && content_length > 0) {
      request.body.resize(content_length);
    }

    Response response = router.dispatch(request);

    std::string head_out =
        "HTTP/1.1 " + std::to_string(response.status) + " " + status_text(response.status) + "\r\n";
    for (const auto& header : response.headers) {
      head_out += header.name + ": " + header.value + "\r\n";
    }
    head_out += "Connection: close\r\n";
    if (!response.stream) {
      head_out += "Content-Length: " + std::to_string(response.body.size()) + "\r\n";
    }
    head_out += "\r\n";

    if (!send_all(fd, head_out)) {
      ::close(fd);
      return;
    }

    if (response.stream) {
      SocketStream stream(fd);
      response.stream(stream);
    } else if (!response.body.empty()) {
      (void)send_all(fd, response.body);
    }
    ::close(fd);
  }

  void accept_loop() {
    while (running.load(std::memory_order_relaxed)) {
      sockaddr_in client_addr{};
      socklen_t client_len = sizeof(client_addr);
      const int client =
          ::accept(listen_fd, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
      if (client < 0) {
        if (errno == EINTR) {
          continue;
        }
        break;  // listen socket closed
      }
      int fd = client;
      workers->post([this, fd] { handle_connection(fd); });
    }
  }
#endif  // !_WIN32
};

HttpServer::HttpServer(ServerOptions options, Router router) : impl_(std::make_unique<Impl>()) {
  impl_->options = std::move(options);
  impl_->router = std::move(router);
}

HttpServer::~HttpServer() {
  stop();
}

core::Status HttpServer::start() {
#if defined(_WIN32)
  return core::fail(core::ErrorCode::Unavailable,
                    "the built-in HTTP server requires POSIX sockets");
#else
  if (impl_->running.load()) {
    return {};
  }

  impl_->listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (impl_->listen_fd < 0) {
    return core::fail(core::ErrorCode::Internal,
                      std::string("socket() failed: ") + std::strerror(errno));
  }
  int yes = 1;
  ::setsockopt(impl_->listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(impl_->options.port);
  if (::inet_pton(AF_INET, impl_->options.host.c_str(), &addr.sin_addr) != 1) {
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  }

  if (::bind(impl_->listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
    const std::string message = std::strerror(errno);
    ::close(impl_->listen_fd);
    impl_->listen_fd = -1;
    return core::fail(core::ErrorCode::Unavailable, "bind() failed: " + message);
  }
  if (::listen(impl_->listen_fd, 64) < 0) {
    const std::string message = std::strerror(errno);
    ::close(impl_->listen_fd);
    impl_->listen_fd = -1;
    return core::fail(core::ErrorCode::Unavailable, "listen() failed: " + message);
  }

  sockaddr_in bound{};
  socklen_t bound_len = sizeof(bound);
  if (::getsockname(impl_->listen_fd, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0) {
    impl_->port = ntohs(bound.sin_port);
  }

  impl_->workers = std::make_unique<core::Scheduler>(
      static_cast<std::size_t>(std::max(1, impl_->options.threads)));
  impl_->running.store(true);
  impl_->accept_thread = std::thread([this] { impl_->accept_loop(); });
  return {};
#endif
}

void HttpServer::stop() {
#if !defined(_WIN32)
  if (!impl_->running.exchange(false)) {
    return;
  }
  if (impl_->options.cancellation) {
    impl_->options.cancellation->cancel();
  }
  if (impl_->listen_fd >= 0) {
    ::shutdown(impl_->listen_fd, SHUT_RDWR);
    ::close(impl_->listen_fd);
    impl_->listen_fd = -1;
  }
  if (impl_->accept_thread.joinable()) {
    impl_->accept_thread.join();
  }
  if (impl_->workers) {
    impl_->workers->stop();
    impl_->workers.reset();
  }
#endif
}

std::uint16_t HttpServer::port() const noexcept {
  return impl_->port;
}

std::string HttpServer::url() const {
  return "http://" + impl_->options.host + ":" + std::to_string(impl_->port);
}

bool HttpServer::running() const noexcept {
  return impl_->running.load();
}

}  // namespace freecoder::server