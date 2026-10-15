#pragma once

#include <string>
#include <utility>
#include <vector>

#include "freecoder/agent/transport.hpp"

namespace freecoder::agent::test {

/// A transport stub that replays a canned response, or feeds canned chunks to
/// the sink for streaming.
class MockHttpClient final : public HttpClient {
 public:
  HttpResponse response;
  std::vector<std::string> chunks;  ///< Fed to the sink when non-empty.
  HttpRequest last_request;
  int calls = 0;

  core::Result<HttpResponse> perform(const HttpRequest& request, const ChunkSink& sink,
                                     core::CancellationToken) override {
    last_request = request;
    ++calls;
    if (sink && !chunks.empty()) {
      for (const auto& chunk : chunks) {
        if (!sink(chunk)) {
          break;
        }
      }
      return response;
    }
    return response;
  }
};

}  // namespace freecoder::agent::test