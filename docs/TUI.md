# Terminal UI (TUI)

`freecoder tui` opens an interactive terminal surface for chatting with the
agent, either against the in-process engine or a remote server.

```bash
# Local engine (uses model.* config or --provider)
freecoder tui

# Against a running server
freecoder --server http://127.0.0.1:8787 --token "$TOKEN" tui
```

## Using it

- Type a prompt and press **Enter** to run the agent. Responses stream in.
- The header shows the active backend and, for the local engine, the configured
  provider and model (e.g. `freecoder | local | openrouter | openai/gpt-4o-mini`);
  it updates immediately when you change them in the options menu.
- Lines starting with `/` are commands:

  | Command   | Action                                   |
  | --------- | ---------------------------------------- |
  | `/help`   | List commands                            |
  | `/tools`  | List registered tools                    |
  | `/models` | List known models from the registry      |
  | `/todos`  | Show the current session todo list       |
  | `/config` | Open the options menu (also `/settings`) |
  | `/clear`  | Clear the transcript                     |
  | `/quit`   | Exit (also `/exit`)                      |

- Editing keys: arrows, Home/End, Backspace, Delete; Up/Down recall history.
- **Ctrl-O** opens the options menu; **Ctrl-C** quits; **Ctrl-D** quits when the
  input is empty.
- Only one run happens at a time; the title shows `*` while busy.

## Options menu

`/config` (or **Ctrl-O**) opens an overlay for editing configuration at runtime:

- **Up/Down** move between settings; **Enter** edits or toggles the selection;
  **Esc** closes the menu; **Ctrl-S** saves.
- Typed settings (Base URL, API key, Temperature, Top P, Max tokens, Timeout)
  open an inline editor; **Enter** applies, **Esc** cancels.
- Boolean and enum settings (Provider, Stream, Log level) cycle through their
  values on **Enter**.
- **Model** opens a picker that lists models from the configured source.

The menu covers the provider settings, OpenRouter's sampling parameters
(`model.temperature`, `model.top_p`, `model.max_tokens`, `model.stream`) and the
engine log level. Changes are applied to the running config immediately: the
local backend rebuilds its model provider, so a new model or provider takes
effect on the next prompt. The API key is masked in the list.

### Provider endpoints

Selecting a provider auto-fills its canonical endpoint into `model.base_url`
(OpenRouter → `https://openrouter.ai/api/v1`, OpenAI → `https://api.openai.com/v1`,
Anthropic → `https://api.anthropic.com`, llama.cpp → `http://127.0.0.1:8080/v1`),
so a single toggle is usually enough. You can still override the base URL
afterwards.

### Model picker

Choosing **Model** and pressing **Enter** opens a submenu that fetches the list
from the provider's own source and lets you pick one (Up/Down, Enter, Esc):

- **OpenRouter** — its catalogue (`GET https://openrouter.ai/api/v1/models`).
- **OpenAI-compatible / llama-server** — `<base_url>/models`.
- **Anthropic** — the Anthropic Models API.

Selecting an entry sets `model.name`. The request uses `model.api_key` when set
(and `OPENROUTER_API_KEY` for OpenRouter).

### Saving

**Ctrl-S** writes the settings changed this session to your project config
(`freecoder.json`/`.jsonc`, creating `freecoder.jsonc` if none exists); existing
file content is preserved. The API key is **never** written to disk — keep it in
the environment (`OPENROUTER_API_KEY`) or the config file's `model.api_key`.

Against a remote server (`--server`) the settings are read from the server's
`GET /v1/config` and are read-only — edit configuration on the server instead.

Each TUI run keeps a single session, so earlier turns remain in context for
follow-up prompts (against a local engine or a remote server).

## Design

The UI is split so the interesting parts are testable without a terminal:

| Piece         | Header / source          | Responsibility                             |
| ------------- | ------------------------ | ------------------------------------------ |
| Key decoding  | `tui/keys.hpp`           | Bytes / escape sequences → `Key`           |
| Line editor   | `tui/line_editor.hpp`    | Cursor, editing, history (pure)            |
| Renderer      | `tui/render.hpp`         | `TuiView` → fixed-size `Frame` (pure)      |
| Settings      | `tui/settings.hpp`       | Options-menu model + value cycling (pure)  |
| Terminal      | `tui/terminal.hpp`       | Raw mode, size, keys, ANSI (POSIX)         |
| App           | `tui/app.hpp`            | Input loop, streaming, commands, options   |
| Backends      | `tui/backends.hpp`       | Local (SDK) and remote (server) engines    |

`render_frame` produces exactly `height` lines of `width` columns plus a cursor
position, so it is unit-tested directly. The terminal layer enters raw mode and
the alternate screen buffer, and restores the previous state on exit.

Streaming: the local backend subscribes to the event bus (`model.delta`) and the
remote backend subscribes to the server's `/v1/events` feed, so partial
responses are shown as they arrive.

## Diff display
When a tool result carries a `diff` field — the built-in `file.write` and
`file.edit` tools emit a unified diff — the TUI renders it inline: additions in
green (`+`), deletions in red (`-`), hunk/file headers bold. The renderer walks
the unified diff (`tui::render_diff`) into styled lines, and the terminal maps
each `LineStyle` onto an ANSI attribute.

> The TUI requires an interactive terminal; if stdin/stdout are not a TTY it
> prints a message and exits.

## Todos

When the agent uses `todo.write`, the TUI shows the list at the end of the turn
(`[ ]` pending, `[~]` in progress, `[x]` done, `[-]` cancelled, with priority in
parentheses). `/todos` prints the current list on demand. The local backend reads
it through the `todo.read` tool; a remote session reports that todos live on the
server.
