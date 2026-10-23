# Terminal UI (TUI)

freecoder includes an interactive terminal interface for working with the agent,
browsing sessions, and monitoring tool execution.

## Launch

```bash
# Local mode (runs agent in-process)
freecoder tui

# Remote mode (connects to a running server)
freecoder --server http://127.0.0.1:8787 tui

# With custom config
freecoder --config ~/.config/freecoder/config.jsonc tui
```

## Interface layout

```
┌─────────────────────────────────────────────────────────────────────┐
│  Chat view                                    [session: abc-123]    │
├─────────────────────────────────────────────────────────────────────┤
│                                                                     │
│  You: reverse this text                                             │
│                                                                     │
│  Assistant: I'll use the echo.reverse tool...                       │
│                                                                     │
│  ┌─ Tool: echo.reverse ──────────────────────────────────────────┐ │
│  │ Status: ● Running  Duration: 0.3s                             │ │
│  │ Input:  {"text": "reverse this text"}                         │ │
│  └──────────────────────────────────────────────────────────────┘ │
│                                                                     │
│  Assistant: The reversed text is: "txet siht esrever"             │
│                                                                     │
├─────────────────────────────────────────────────────────────────────┤
│  [ Esc=close, ↑↓=navigate, Enter=send, /=command ]                 │
└─────────────────────────────────────────────────────────────────────┘
```

### Panels

1. **Chat view** — Conversation history with streaming responses.
2. **Tool panel** — Live status of in-flight tool calls (spinner, duration, input).
3. **Status bar** — Session ID, connection mode, key hints.

## Key bindings

| Key | Action |
|-----|--------|
| `Enter` | Send prompt / activate option / choose model |
| `Tab` | Autocomplete slash command (e.g. `/m` → `/model`) |
| `↑` `↓` | Recall command history / navigate list items |
| `PgUp` `PgDn` | Scroll transcript history up/down |
| `Ctrl+A` / `Home` | Move cursor to beginning of input line |
| `Ctrl+E` / `End` | Move cursor to end of input line / return to bottom |
| `Ctrl+W` / `Alt+⌫` | Delete word backwards |
| `Alt+D` | Delete word forwards |
| `Ctrl+K` | Kill line from cursor to end |
| `Ctrl+U` | Kill line from cursor to start |
| `Alt+B` / `Ctrl+←` | Move cursor backward one word |
| `Alt+F` / `Ctrl+→` | Move cursor forward one word |
| `Ctrl+O` | Open / close options configuration overlay |
| `Ctrl+S` | Save options to configuration file |
| `Ctrl+L` | Redraw / clear terminal screen |
| `Esc` (double) | Cancel in-flight agent turn cooperatively |
| `Ctrl+C` | Exit freecoder TUI |
| `Ctrl+D` | Exit when input line is empty |

### Double-Escape cancellation

Pressing `Esc` twice cancels the current agent turn:
- Sends cancellation signal to the provider stream.
- Cancels any running tool executions via `CancellationToken`.
- Returns to the prompt with a "cancelling…" notice.

## Commands

Type `/` or press `Tab` to discover and autocomplete commands:

| Command | Description |
|---------|-------------|
| `/help` | Show interactive guide of commands and keyboard shortcuts |
| `/model [id]` | Switch active model directly or open the search-filterable picker |
| `/models` | List available models for configured provider |
| `/tools` | List registered agent tools |
| `/todos` | Show current todo list |
| `/pinned` | Show messages pinned into the session context |
| `/status` | Display engine, provider, model, endpoint, and session info |
| `/sessions` | List saved sessions (newest first) |
| `/sessions <id>` | Resume a session (`/session new` starts a fresh session) |
| `/config`, `/settings` | Open options configuration menu (`Ctrl-O`) |
| `/clear` | Clear conversation transcript |
| `/quit`, `/exit` | Exit TUI |

### `/sessions` command

```
┌─ Sessions ────────────────────────────────────────────────────────┐
│  ▸ 2026-01-15 14:32  abc-123  "reverse this text" (12 msgs)      │
│    2026-01-15 10:15  def-456  "debug the build" (8 msgs)          │
│    2026-01-14 09:00  ghi-789  "write a plugin" (24 msgs)          │
└────────────────────────────────────────────────────────────────────┘
```

- `↑` `↓` to navigate
- `Enter` to resume the selected session
- `Esc` to close

### `/pinned` command

Lists the messages pinned into the active session's context:

```
pinned messages (injected before the latest user turn):
  [0] user: prefer table-driven tests
  [1] user: remember the API key lives in .env
```

Pins are managed by the `pin.message` / `unpin.message` / `list.pinned` /
`clear.pinned` tools (at most five are kept; pinning a sixth evicts the
oldest). The remote backend reports that pinned context is managed by the
server.

## Local vs Remote mode

| Aspect | Local (`freecoder tui`) | Remote (`freecoder --server URL tui`) |
|--------|------------------------|--------------------------------------|
| Agent execution | In-process | Server process |
| Plugins | Loaded locally | Loaded on server |
| Sessions | Local SQLite | Server SQLite |
| Pinned context | Local session metadata (`/pinned`) | Server-managed |
| Tools | Local registry | Server registry |
| Cancellation | Direct `CancellationToken` | HTTP `DELETE /agent/run` + SSE |
| Latency | None | Network RTT |

Both modes share the same rendering code (`tui/render.hpp`).

## Configuration

```jsonc
{
  "tui": {
    "theme": "dark",           // "dark", "light", "auto"
    "streaming": true,         // show partial responses
    "tool_panel": true,        // show tool call panel
    "max_history": 1000,       // chat lines to keep
    "mouse": true              // enable mouse support
  }
}
```

Environment:
```bash
export FREECODER__TUI__THEME=light
export FREECODER__TUI__STREAMING=false
```

## Architecture

```
┌─────────────┐
│   TUI App   │  (tui/app.hpp) — main loop, input handling, state
└──────┬──────┘
       │
       ▼
┌─────────────────────────────────────┐
│         Backend (interface)         │
│  ┌─────────────┐  ┌─────────────┐  │
│  │  Local      │  │  Remote     │  │
│  │  Backend    │  │  Backend    │  │
│  └─────────────┘  └─────────────┘  │
└─────────────────────────────────────┘
       │                    │
       ▼                    ▼
┌─────────────┐      ┌─────────────┐
│  Client     │      │  HTTP + SSE │
│  (in-proc)  │      │  (to server)│
└─────────────┘      └─────────────┘
```

### Backend abstraction

Both backends implement `tui::Backend`:
```cpp
class Backend {
public:
    virtual ~Backend() = default;
    virtual Result<void> run(CancellationToken) = 0;  // blocking event loop
    virtual void send_prompt(std::string) = 0;
    virtual void cancel() = 0;
    virtual void subscribe_events(EventCallback) = 0;
};
```

- **LocalBackend** — holds a `Client`, runs agent directly, subscribes to local `EventBus`.
- **RemoteBackend** — holds `server::Client`, sends HTTP requests, connects to `/events` SSE.

### Rendering

`tui/render.hpp` uses a simple immediate-mode layout:
- Computes panel rects from terminal size.
- Renders chat messages with word-wrap.
- Shows tool calls with animated spinner and elapsed time.
- Uses ANSI escape codes (no external dependency).

## Session persistence in TUI

- Sessions are saved to SQLite automatically (same as CLI).
- `/sessions` lists sessions from the active store (local or remote).
- Resuming a session loads its message history into the chat view.
- `/pinned` lists the pinned context messages of the active session; they are
  injected into every model request.
- The current session ID is shown in the header.

## Customization

### Themes

Built-in themes: `dark` (default), `light`. Custom themes can be added by
extending `tui::Theme` in `tui/render.hpp`.

### Mouse support

When `tui.mouse` is `true` (default):
- Click to focus panels
- Scroll wheel to scroll chat
- Click tool panel to expand/collapse

Disable with `tui.mouse = false` or `FREECODER__TUI__MOUSE=false`.

## Troubleshooting

| Issue | Fix |
|-------|-----|
| Garbled output | Ensure `TERM` is set (e.g. `xterm-256color`) |
| Input lag | Disable streaming: `tui.streaming = false` |
| Colors wrong | Try `tui.theme = light` or check terminal supports 256 colors |
| Remote disconnect | Check server is running; try `freecoder --server URL events '*'` |

## Embedding

```cpp
#include "freecoder/tui/app.hpp"
#include "freecoder/sdk/client.hpp"

auto client = freecoder::sdk::Client::create({...});
if (!client) { /* handle error */ }

freecoder::tui::App app(*client);
app.run();  // blocks until Esc/Esc or /quit
```

For remote mode:
```cpp
#include "freecoder/tui/backends.hpp"
#include "freecoder/server/client.hpp"

freecoder::server::Client server_client("http://127.0.0.1:8787", "token");
freecoder::tui::RemoteBackend backend(server_client);
freecoder::tui::App app(std::move(backend));
app.run();
```