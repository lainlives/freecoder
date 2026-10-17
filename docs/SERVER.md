# HTTP Server & Client Mode

freecoder includes a lightweight HTTP server that exposes the agent, tools, and
sessions over a REST API + Server-Sent Events. Multiple CLI clients can connect
to a single server instance ("client mode"), sharing plugins, configuration, and
session state.

## Server usage

```bash
# Start server in foreground
freecoder serve --port 8787

# Start with bearer token auth
freecoder serve --port 8787 --auth-token my-secret

# Run in background
freecoder serve --port 8787 --daemon
```

Configuration (all under `server` key):
```jsonc
{
  "server": {
    "host": "127.0.0.1",    // bind address
    "port": 8787,           // port
    "auth": {
      "enabled": false,     // enable bearer token auth
      "token": "secret"     // required if enabled
    },
    "cors": {
      "enabled": true,      // allow browser clients
      "origin": "*"         // allowed origin
    }
  }
}
```

Environment variables:
```bash
export FREECODER__SERVER__HOST=0.0.0.0
export FREECODER__SERVER__PORT=9090
export FREECODER__SERVER__AUTH__ENABLED=true
export FREECODER__SERVER__AUTH__TOKEN=my-secret
```

## Client mode

Connect any `freecoder` command to a running server:

```bash
# List tools from server
freecoder --server http://127.0.0.1:8787 tools

# Run agent against server
freecoder --server http://127.0.0.1:8787 agent "summarize this file"

# Stream events
freecoder --server http://127.0.0.1:8787 events '*'

# Interactive TUI against server
freecoder --server http://127.0.0.1:8787 tui
```

With auth:
```bash
freecoder --server http://127.0.0.1:8787 --server-token my-secret tools
```

The CLI automatically adds `Authorization: Bearer <token>` when `--server-token`
is provided or `FREECODER__SERVER__TOKEN` is set.

## REST API

Base path: `/v1`

### Tools

| Method | Path | Description |
|--------|------|-------------|
| `GET` | `/tools` | List all registered tools |
| `GET` | `/tools/:id` | Get tool descriptor |
| `POST` | `/tools/:id/call` | Invoke a tool |

**Call tool request:**
```json
{
  "input": { "text": "hello" },
  "session_id": "optional-uuid"
}
```

**Call tool response:**
```json
{
  "ok": true,
  "output": { "text": "olleh" },
  "error": null
}
```

### Sessions

| Method | Path | Description |
|--------|------|-------------|
| `GET` | `/sessions` | List sessions (newest first) |
| `POST` | `/sessions` | Create new session |
| `GET` | `/sessions/:id` | Get session with messages |
| `DELETE` | `/sessions/:id` | Delete session |

**Create session request:**
```json
{
  "title": "optional title"
}
```

**Session response:**
```json
{
  "id": "uuid",
  "title": "optional title",
  "created_at": "2026-01-15T10:30:00Z",
  "updated_at": "2026-01-15T10:35:00Z",
  "messages": [
    { "role": "user", "content": "hi", "timestamp": "..." },
    { "role": "assistant", "content": "hello!", "timestamp": "..." }
  ]
}
```

### Agent

| Method | Path | Description |
|--------|------|-------------|
| `POST` | `/agent/run` | Run a single agent turn |

**Run agent request:**
```json
{
  "prompt": "reverse this text",
  "session_id": "optional-uuid",
  "model": "optional-model-override",
  "stream": true
}
```

With `stream: true`, the response is Server-Sent Events (see Events below).
With `stream: false`, the response is a JSON object with the final result.

### Events (SSE)

| Method | Path | Description |
|--------|------|-------------|
| `GET` | `/events` | Event stream (all events) |
| `GET` | `/events/:type` | Filtered stream (e.g. `/events/ToolCall`) |

Event types:
- `AgentStart` — agent turn began
- `AgentStep` — step completed (provider call or tool execution)
- `ToolCall` — tool invocation started
- `ToolResult` — tool completed (success or error)
- `AgentFinish` — agent turn ended
- `LogMessage` — structured log line

Each event is a JSON object with `type`, `timestamp`, and `data` fields.

Example:
```bash
curl -N http://127.0.0.1:8787/v1/events
# data: {"type":"AgentStart","timestamp":"...","data":{"session_id":"..."}}
# data: {"type":"ToolCall","timestamp":"...","data":{"tool_id":"echo.reverse","input":{...}}}
```

### Health

| Method | Path | Description |
|--------|------|-------------|
| `GET` | `/health` | Liveness probe (`{"status":"ok"}`) |

## Architecture

```
┌─────────────┐     HTTP/1.1 + SSE      ┌─────────────┐
│  Client     │ ◄──────────────────────► │  Server     │
│  (CLI/TUI)  │                         │  (freecoder │
└─────────────┘                         │   serve)    │
                                        └──────┬──────┘
                                               │
                    ┌──────────────────────────┼──────────────────────────┐
                    ▼                          ▼                          ▼
             ┌─────────────┐            ┌─────────────┐            ┌─────────────┐
             │ ToolRegistry│            │  SessionStore│           │  EventBus   │
             └─────────────┘            └─────────────┘            └─────────────┘
                    │                          │                          │
                    ▼                          ▼                          ▼
             ┌─────────────────────────────────────────────────────────────────┐
             │                        Agent (optional)                         │
             └─────────────────────────────────────────────────────────────────┘
```

The server owns a `Client` instance (same as the CLI). All endpoints delegate to
the `Client`'s public methods. This ensures identical behavior between local
and remote operation.

### Request handling

1. HTTP request arrives on the server thread.
2. Request is dispatched to a scheduler task (thread pool).
3. The task calls the appropriate `Client` method.
4. Response is serialized and sent back.

SSE connections are long-lived; the server holds the connection and pushes
events from the `EventBus` subscription.

### Concurrency

- The server uses a fixed thread pool (shared with the `Client`'s `Scheduler`).
- `ToolRegistry` is thread-safe (mutex).
- `SessionStore` uses SQLite serialized mode.
- `EventBus` dispatches on scheduler threads.

## Embedding the server

```cpp
#include "freecoder/server/http.hpp"
#include "freecoder/sdk/client.hpp"

auto client = freecoder::sdk::Client::create({...});
if (!client) { /* handle error */ }

freecoder::server::HttpServer server(*client, {
    .host = "127.0.0.1",
    .port = 8787,
    .auth_token = "secret"  // optional
});

server.start();  // blocks
// or server.start_async(); // returns immediately
```

## Client SDK

`freecoder::server::Client` provides a C++ wrapper over the REST API:

```cpp
#include "freecoder/server/client.hpp"

freecoder::server::Client client("http://127.0.0.1:8787", "optional-token");

auto tools = client.list_tools();
auto result = client.call_tool("echo.reverse", {{"text", "hi"}});
auto sessions = client.list_sessions();
auto session = client.create_session("my session");
auto events = client.stream_events(); // returns a callback-based stream
```

## CORS

For browser-based clients, enable CORS:
```jsonc
{
  "server": {
    "cors": {
      "enabled": true,
      "origin": "https://my-app.example.com"
    }
  }
}
```

## Security notes

- **Authentication**: Bearer tokens only. Use HTTPS in production.
- **Network exposure**: Bind to `127.0.0.1` unless you intentionally expose the server.
- **Rate limiting**: Not built-in. Use a reverse proxy (nginx, Caddy) for rate limits.
- **Tool sandboxing**: Tools run with the server's permissions. Use OS-level sandboxing if needed.
- **Session data**: Stored in SQLite at `~/.freecoder/sessions.db` (mode 0600).

## Performance

- The HTTP server is single-threaded for the accept loop + thread pool for work.
- Typical latency overhead: ~1-2ms per request vs direct in-process calls.
- SSE connections consume one thread pool slot each while active.
- For high concurrency, run multiple server instances behind a load balancer.