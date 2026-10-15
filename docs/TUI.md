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
- Lines starting with `/` are commands:

  | Command   | Action                                   |
  | --------- | ---------------------------------------- |
  | `/help`   | List commands                            |
  | `/tools`  | List registered tools                    |
  | `/models` | List known models from the registry      |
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
  **Esc** closes the menu.
- Typed settings (Model, Base URL, API key, Temperature, Top P, Max tokens,
  Timeout) open an inline editor; **Enter** applies, **Esc** cancels.
- Boolean and enum settings (Provider, Stream, Log level) cycle through their
  values on **Enter**.

The menu covers the provider settings, OpenRouter's sampling parameters
(`model.temperature`, `model.top_p`, `model.max_tokens`, `model.stream`) and the
engine log level. Changes are applied to the running config immediately: the
local backend rebuilds its model provider, so a new model or provider takes
effect on the next prompt. The API key is masked in the list.

Against a remote server (`--server`) the settings are read from the server's
`GET /v1/config` and are read-only — edit configuration on the server instead.

> Options edited here live for the session only; to persist them, put the same
> keys in `freecoder.jsonc`.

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

> The TUI requires an interactive terminal; if stdin/stdout are not a TTY it
> prints a message and exits.
