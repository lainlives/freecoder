#include "freecoder/agent/transport.hpp"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <string>
#include <vector>

#if defined(FREECODER_HAVE_CURL)
#include <curl/curl.h>
#endif

namespace freecoder::agent {

std::string HttpResponse::header(std::string_view name) const {
  for (const auto& entry : headers) {
    if (entry.name.size() == name.size() &&
        std::equal(entry.name.begin(), entry.name.end(), name.begin(), [](char a, char b) {
          return std::tolower(static_cast<unsigned char>(a)) ==
                 std::tolower(static_cast<unsigned char>(b));
        })) {
      return entry.value;
    }
  }
  return {};
}

#if defined(FREECODER_HAVE_CURL)

namespace {

/// Process-wide libcurl initialization, performed once on first use.
[[nodiscard]] bool ensure_global_init() {
  static const bool ok = [] { return curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK; }();
  return ok;
}

void trim_cr(std::string& line) {
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
    line.pop_back();
  }
}

std::string trim(const std::string& value) {
  const auto first = value.find_first_not_of(" \t");
  if (first == std::string::npos) {
    return {};
  }
  const auto last = value.find_last_not_of(" \t");
  return value.substr(first, last - first + 1);
}

struct TransferContext {
  HttpResponse* response = nullptr;
  const HttpClient::ChunkSink* sink = nullptr;
  core::CancellationToken cancellation;
  bool aborted = false;
};

size_t write_callback(char* data, size_t size, size_t nmemb, void* userdata) {
  const size_t total = size * nmemb;
  auto* ctx = static_cast<TransferContext*>(userdata);
  if (ctx->sink != nullptr && *ctx->sink) {
    if (!(*ctx->sink)(std::string_view(data, total))) {
      ctx->aborted = true;
      return 0;  // abort transfer
    }
  } else {
    ctx->response->body.append(data, total);
  }
  return total;
}

size_t header_callback(char* data, size_t size, size_t nmemb, void* userdata) {
  const size_t total = size * nmemb;
  auto* ctx = static_cast<TransferContext*>(userdata);
  std::string line(data, total);
  trim_cr(line);
  if (line.empty()) {
    return total;  // end of a header block
  }
  const auto colon = line.find(':');
  if (colon == std::string::npos) {
    return total;  // status line: "HTTP/1.1 200 OK"
  }
  HttpHeader header_entry;
  header_entry.name = trim(line.substr(0, colon));
  header_entry.value = trim(line.substr(colon + 1));
  ctx->response->headers.push_back(std::move(header_entry));
  return total;
}

int xferinfo_callback(void* clientp, curl_off_t /*dltotal*/, curl_off_t /*dlnow*/,
                      curl_off_t /*ultotal*/, curl_off_t /*ulnow*/) {
  auto* ctx = static_cast<TransferContext*>(clientp);
  if (ctx->cancellation.is_cancelled()) {
    ctx->aborted = true;
    return 1;  // non-zero aborts the transfer
  }
  return 0;
}

}  // namespace

bool curl_available() noexcept {
  return ensure_global_init();
}

CurlHttpClient::CurlHttpClient() {
  if (ensure_global_init()) {
    curl_ = curl_easy_init();
  }
}

CurlHttpClient::~CurlHttpClient() {
  if (curl_ != nullptr) {
    curl_easy_cleanup(static_cast<CURL*>(curl_));
  }
}

core::Result<HttpResponse> CurlHttpClient::perform(const HttpRequest& request,
                                                   const ChunkSink& sink,
                                                   core::CancellationToken cancellation) {
  if (curl_ == nullptr) {
    return core::fail(core::ErrorCode::Unavailable, "libcurl is not initialized");
  }
  if (request.url.empty()) {
    return core::fail(core::ErrorCode::InvalidArgument, "request URL is empty");
  }

  CURL* handle = static_cast<CURL*>(curl_);
  curl_easy_reset(handle);

  HttpResponse response;
  TransferContext ctx{&response, &sink, cancellation, false};

  curl_easy_setopt(handle, CURLOPT_URL, request.url.c_str());
  curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, write_callback);
  curl_easy_setopt(handle, CURLOPT_WRITEDATA, &ctx);
  curl_easy_setopt(handle, CURLOPT_HEADERFUNCTION, header_callback);
  curl_easy_setopt(handle, CURLOPT_HEADERDATA, &ctx);
  curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT_MS,
                   static_cast<long>(request.connect_timeout.count()));
  curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS, static_cast<long>(request.timeout.count()));
  curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, request.follow_redirects ? 1L : 0L);
  curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, xferinfo_callback);
  curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &ctx);
  curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(handle, CURLOPT_USERAGENT, "freecoder/0.1");

  struct curl_slist* header_list = nullptr;
  for (const auto& header : request.headers) {
    const std::string line = header.name + ": " + header.value;
    header_list = curl_slist_append(header_list, line.c_str());
  }
  if (header_list != nullptr) {
    curl_easy_setopt(handle, CURLOPT_HTTPHEADER, header_list);
  }

  if (request.method == "POST") {
    curl_easy_setopt(handle, CURLOPT_POST, 1L);
    curl_easy_setopt(handle, CURLOPT_POSTFIELDS, request.body.c_str());
    curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.body.size()));
  } else if (request.method != "GET") {
    curl_easy_setopt(handle, CURLOPT_CUSTOMREQUEST, request.method.c_str());
    if (!request.body.empty()) {
      curl_easy_setopt(handle, CURLOPT_POSTFIELDS, request.body.c_str());
      curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.body.size()));
    }
  }

  const CURLcode code = curl_easy_perform(handle);
  if (header_list != nullptr) {
    curl_slist_free_all(header_list);
  }

  if (code != CURLE_OK) {
    if (ctx.aborted && cancellation.is_cancelled()) {
      return core::fail(core::ErrorCode::Cancelled, "http request cancelled");
    }
    return core::fail(core::ErrorCode::Unavailable,
                      std::string("http transport error: ") + curl_easy_strerror(code));
  }

  long status = 0;
  curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
  response.status = status;
  return response;
}

#endif  // FREECODER_HAVE_CURL

}  // namespace freecoder::agent