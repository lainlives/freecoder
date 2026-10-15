# Server & Client Mode

`freecoder` can run as a small HTTP server so several clients share one engine
(tools, MCP servers, sessions, and the model provider).

## Starting a server

```bash
freecoder serve --host 127.0.0.1 --port 8787
```

The server prints its URL and whether a model provider is configured. A provider
comes from `model.*` config (see [PROVIDERS.md](PROVIDERS.md)) or from
`--provider`/`--model`; without one, `/v1/agent/run` returns `503` while the
tool and session endpoints still work.

```bash
freecoder --provider openrouter --model openai/gpt-4o-mini serve --port 8787
```

> The built-in HTTP server is dependency-free (POSIX sockets) and listens on the
> loopback interface by default. Enable authentication before exposing it to any
> network you do not fully trust.

## Authentication

When a token is configured, every request except `GET /health` must carry
`Authorization: Bearer <token>`. Comparisons are constant-time.

Provide the token one of three ways:

```bash
freecoder serve --port 8787 --token "$MY_TOKEN"          # flag
export FREECODER_SERVER_TOKEN="$MY_TOKEN"                 # environment
```

```jsonc
// freecoder.jsonc
{ "server": { "token": "…" } }
```

Clients send it with `--token` or `FREECODER_SERVER_TOKEN`:

```bash
freecoder --server http://127.0.0.1:8787 --token "$MY_TOKEN" tools
```

`/health` is intentionally unauthenticated so liveness probes work without
secrets. Without a token the server logs a warning and runs open — bind it to
loopback in that case.

## Talking to a server

Pass `--server URL` and the usual commands run remotely:

```bash
freecoder --server http://127.0.0.1:8787 info
freecoder --server http://127.0.0.1:8787 tools
freecoder --server http://127.0.0.1:8787 models
freecoder --server http://127.0.0.1:8787 call core.echo '{"text":"hi"}'
freecoder --server http://127.0.0.1:8787 agent "summarize this"
freecoder --server http://127.0.0.1:8787 events session.*   # stream live events
```

Many clients can connect to the same server concurrently.

## Multi-turn sessions

A session carries conversation context between requests, so the model sees
earlier turns. Pass `session_id` to `/v1/agent/run`, or use `--session` on the
CLI. The server persists sessions (and, when configured, to a SQLite file):

```bash
freecoder serve --port 8787                       # in-memory sessions
# or persist to disk:
freecoder --session-db freecoder.db serve --port 8787
```

```bash
# First turn creates a session and prints its id
freecoder --server http://127.0.0.1:8787 agent "My name is Ada."
# session: ses_...

# Continue it
freecoder --server http://127.0.0.1:8787 --session ses_... agent "What is my name?"
```

Locally (no server) the same applies with `--session-db PATH --session ID`. The
`session_id` returned by `/v1/agent/run` is reused across turns; the response
`transcript` is the whole conversation.

## HTTP API

| Method | Path                       | Purpose                                  |
| ------ | -------------------------- | ---------------------------------------- |
| GET    | `/health`                  | Liveness, version, tool/plugin counts    |
| GET    | `/v1/tools`                | List registered tools                    |
| POST   | `/v1/tools/:id/invoke`     | Invoke a tool; body `{"input": {...}}`   |
| GET    | `/v1/models`               | Models (live catalogue or built-in)      |
| GET    | `/v1/config`               | Provider/model/sampling settings (no key)|
| POST   | `/v1/registry/resolve`     | Resolve a model + fallback chain         |
| POST   | `/v1/agent/run`            | Run the agent; body `{"prompt": "..."}`  |
| POST   | `/v1/sessions`             | Create a session                         |
| GET    | `/v1/sessions/:id/messages`| Persisted transcript                     |
| GET    | `/v1/sessions/:id/events`  | Persisted event log                      |
| GET    | `/v1/events?topic=`        | Server-sent event stream (live)          |

Example:

```bash
curl -s localhost:8787/health | jq
curl -s -XPOST localhost:8787/v1/tools/core.echo/invoke \
     -d '{"input":{"hello":"world"}}' | jq
curl -s -XPOST localhost:8787/v1/agent/run \
     -d '{"prompt":"say hi"}' | jq
```

`/v1/agent/run` returns `{state, steps, session_id, error, transcript}`; `state`
is one of `done`, `cancelled`, or `failed`.

### Model catalogue

`GET /v1/models` serves the live OpenRouter catalogue when one is configured, and
otherwise the built-in registry. The server refreshes the catalogue at most once
every five minutes and keeps serving the last good list across a failed refresh,
so the endpoint is served from cache after warm-up rather than blocking on the
network. `POST /v1/registry/resolve` resolves against the same catalogue.

Live listing is on by default for builds with libcurl; disable it with:

```jsonc
{ "server": { "live_models": false } }
```

A build without libcurl always serves the built-in registry.

### Event stream

`GET /v1/events?topic=<pattern>` streams bus events as SSE. Patterns support
exact topics and prefixes (`session.*`, `*`). `model.delta` events carry streamed
model text.

```bash
curl -N 'localhost:8787/v1/events?topic=*'
```

## Embedding

```cpp
#include "freecoder/server/api.hpp"
#include "freecoder/server/http.hpp"

auto shutdown = std::make_shared<freecoder::core::CancellationSource>();
freecoder::server::ApiContext context{client.get(), provider, shutdown->token()};

freecoder::server::ServerOptions options;
options.host = "127.0.0.1";
options.port = 8787;
options.cancellation = shutdown;

freecoder::server::HttpServer server(options, freecoder::server::make_router(context));
server.start();
```

A client can be embedded too via `freecoder::server::Client`, which speaks the
same API over any `freecoder::agent::HttpClient`.
