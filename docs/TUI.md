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
  | `/clear`  | Clear the transcript                     |
  | `/quit`   | Exit (also `/exit`)                      |

- Editing keys: arrows, Home/End, Backspace, Delete; Up/Down recall history.
- **Ctrl-C** quits; **Ctrl-D** quits when the input is empty.
- Only one run happens at a time; the title shows `*` while busy.

Each TUI run keeps a single session, so earlier turns remain in context for
follow-up prompts (against a local engine or a remote server).

## Design

The UI is split so the interesting parts are testable without a terminal:

| Piece         | Header / source          | Responsibility                             |
| ------------- | ------------------------ | ------------------------------------------ |
| Key decoding  | `tui/keys.hpp`           | Bytes / escape sequences → `Key`           |
| Line editor   | `tui/line_editor.hpp`    | Cursor, editing, history (pure)            |
| Renderer      | `tui/render.hpp`         | `TuiView` → fixed-size `Frame` (pure)      |
| Terminal      | `tui/terminal.hpp`       | Raw mode, size, keys, ANSI (POSIX)         |
| App           | `tui/app.hpp`            | Input loop, streaming, commands            |
| Backends      | `tui/backends.hpp`       | Local (SDK) and remote (server) engines    |

`render_frame` produces exactly `height` lines of `width` columns plus a cursor
position, so it is unit-tested directly. The terminal layer enters raw mode and
the alternate screen buffer, and restores the previous state on exit.

Streaming: the local backend subscribes to the event bus (`model.delta`) and the
remote backend subscribes to the server's `/v1/events` feed, so partial
responses are shown as they arrive.

> The TUI requires an interactive terminal; if stdin/stdout are not a TTY it
> prints a message and exits.
