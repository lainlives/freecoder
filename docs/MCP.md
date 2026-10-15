# MCP (Model Context Protocol)

`freecoder` can act as an **MCP host**: it connects to MCP servers and exposes
their tools to the agent and to plugins. Both transports from the MCP
specification are supported:

- **stdio** — the client spawns the server process and speaks newline-delimited
  JSON-RPC over stdin/stdout.
- **Streamable HTTP** — one JSON-RPC message per HTTP POST (with session and
  protocol-version headers).

## Configuration

Declare servers under `mcp.servers` in `freecoder.jsonc`:

```jsonc
{
  "mcp": {
    "servers": [
      {
        "name": "filesystem",
        "command": ["npx", "-y", "@modelcontextprotocol/server-filesystem", "/tmp"]
      },
      {
        "name": "remote",
        "url": "https://example.com/mcp"
      }
    ]
  }
}
```

On startup the client performs the `initialize` handshake, sends
`notifications/initialized`, calls `tools/list`, and registers each tool with id
`<name>.<tool>` (e.g. `filesystem.read_file`). Servers that fail to start are
logged and skipped.

```bash
# Tools from MCP servers now appear alongside native tools
freecoder tools
# core.echo  (Echo)
# filesystem.read_file  (read_file)
# ...

freecoder call filesystem.read_file '{"path":"/tmp/x"}'
```

The same servers are loaded when running `freecoder serve`, so remote clients see
the MCP tools too.

## How it works

| Piece            | Header / source          | Responsibility                              |
| ---------------- | ------------------------ | ------------------------------------------- |
| Transport        | `mcp/transport.hpp`      | `StdioTransport`, `HttpTransport`           |
| Client           | `mcp/client.hpp`         | `initialize`, `tools/list`, `tools/call`    |
| Bridge           | `mcp/bridge.hpp`         | Register MCP tools into `ToolRegistry`      |

### Protocol details

- JSON-RPC 2.0, protocol version `2025-06-18`.
- Requests are matched to responses by `id`; notifications are ignored.
- `tools/call` results are mapped to `ToolResult`: the `content` array is
  exposed as `output.content`, its text is concatenated into `output.text`, and
  an `isError: true` result surfaces as a tool error.
- stdio messages are one JSON object per line; non-JSON lines are skipped.

## Embedding

```cpp
#include "freecoder/mcp/bridge.hpp"
#include "freecoder/mcp/transport.hpp"

using namespace freecoder;

auto transport = std::make_unique<mcp::StdioTransport>(
    std::vector<std::string>{"npx", "-y", "@modelcontextprotocol/server-filesystem", "/tmp"});
mcp::McpClient client(std::move(transport));
client.initialize();
mcp::register_tools(client, registry, "filesystem");  // keep `client` alive
```

> Registered tools hold a reference to the `McpClient`, so the client must
> outlive the registry entries.
