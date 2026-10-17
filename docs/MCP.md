# Model Context Protocol (MCP) Client

freecoder includes an MCP client that connects to MCP servers (via stdio or
Streamable HTTP) and bridges their tools into freecoder's `ToolRegistry`. This
allows the agent to use tools provided by any MCP-compatible server.

## Quick start

```bash
# Connect to an MCP server over stdio (launches the server process)
freecoder mcp connect --stdio -- npx -y @modelcontextprotocol/server-filesystem /tmp

# Connect via Streamable HTTP
freecoder mcp connect --http http://127.0.0.1:3000/mcp

# List bridged tools
freecoder mcp tools

# Call an MCP tool
freecoder mcp call mcp.read_file '{"path": "/tmp/test.txt"}'
```

## Configuration

```jsonc
{
  "mcp": {
    "servers": [
      {
        "name": "filesystem",
        "transport": "stdio",
        "command": "npx",
        "args": ["-y", "@modelcontextprotocol/server-filesystem", "/tmp"],
        "env": {}
      },
      {
        "name": "github",
        "transport": "http",
        "url": "http://127.0.0.1:3000/mcp",
        "headers": { "Authorization": "Bearer ..." }
      }
    ]
  }
}
```

Environment variables:
```bash
export FREECODER__MCP__SERVERS__0__NAME=filesystem
export FREECODER__MCP__SERVERS__0__TRANSPORT=stdio
export FREECODER__MCP__SERVERS__0__COMMAND=npx
export FREECODER__MCP__SERVERS__0__ARGS='["-y","@modelcontextprotocol/server-filesystem","/tmp"]'
```

## How it works

```
┌─────────────┐     MCP Protocol      ┌──────────────────┐
│  freecoder  │ ◄───────────────────► │   MCP Server     │
│  (client)   │   stdio or HTTP       │  (filesystem,    │
└──────┬──────┘                       │   github, etc.)  │
       │                              └──────────────────┘
       ▼
┌──────────────────┐
│  ToolRegistry    │  Tools appear as: mcp.<server_name>.<tool_name>
└──────────────────┘
       │
       ▼
┌──────────────────┐
│      Agent       │  Agent calls mcp.* tools like any other tool
└──────────────────┘
```

### Connection lifecycle

1. **Configure** — `mcp.servers` array in config (or CLI `--mcp-*` flags).
2. **Initialize** — On `Client::start()`, the MCP client:
   - Launches stdio processes or connects to HTTP endpoints.
   - Performs MCP `initialize` handshake (protocol version, capabilities).
   - Calls `tools/list` to discover available tools.
3. **Bridge** — Each MCP tool is wrapped and registered in `ToolRegistry`
   with ID `mcp.<server_name>.<tool_name>`.
4. **Execute** — When the agent calls a bridged tool:
   - The wrapper forwards the call via MCP `tools/call`.
   - Result is returned to the agent.
5. **Shutdown** — On `Client` destruction, connections are closed gracefully.

## Supported transports

| Transport | Description |
|-----------|-------------|
| `stdio` | Launches a subprocess; communicates over stdin/stdout (JSON-RPC). |
| `http` | Streamable HTTP (POST to `/mcp` with SSE for responses). |

## Tool bridging

MCP tools are exposed with a namespaced ID:

```
mcp.filesystem.read_file
mcp.filesystem.write_file
mcp.github.list_repos
```

The tool's input schema is taken directly from the MCP `tools/list` response
and validated before each call.

## CLI commands

| Command | Description |
|---------|-------------|
| `freecoder mcp connect` | Connect to configured MCP servers |
| `freecoder mcp disconnect` | Disconnect all MCP servers |
| `freecoder mcp tools` | List bridged MCP tools |
| `freecoder mcp call <id> <input>` | Invoke an MCP tool directly |

## Server integration

When running `freecoder serve`, MCP servers from the config are connected
automatically. Bridged tools are available via the REST API:

```bash
# List all tools (including MCP)
curl http://127.0.0.1:8787/v1/tools

# Call an MCP tool
curl -X POST http://127.0.0.1:8787/v1/tools/mcp.filesystem.read_file/call \
  -H "Content-Type: application/json" \
  -d '{"input": {"path": "/tmp/test.txt"}}'
```

## Capability policy

MCP tools inherit the capability requirements declared by the MCP server.
If freecoder's capability policy denies a required capability, the tool is
not registered.

Configure policy:
```jsonc
{
  "capabilities": {
    "allow": ["fs.read", "fs.write", "net.http"],
    "deny": ["fs.delete"]
  }
}
```

## Error handling

MCP errors are translated to freecoder `Result`:
- Connection failures → `ErrorCode::Unavailable`
- Protocol errors → `ErrorCode::FailedPrecondition`
- Tool execution errors → `ErrorCode::Internal` (with server error in message)
- Timeout → `ErrorCode::DeadlineExceeded`

## Limitations

- **No resource support** — Only `tools/list` and `tools/call` are implemented.
  MCP resources (`resources/list`, `resources/read`) are not bridged.
- **No sampling** — The `sampling/createMessage` MCP method is not supported.
- **Single client per server** — Each MCP server connection is exclusive to one
  freecoder instance.

## Embedding

```cpp
#include "freecoder/mcp/client.hpp"
#include "freecoder/mcp/transport.hpp"

freecoder::mcp::Client mcp_client;

auto stdio_transport = std::make_unique<freecoder::mcp::StdioTransport>(
    "npx", std::vector<std::string>{"-y", "@modelcontextprotocol/server-filesystem", "/tmp"}
);
auto result = mcp_client.connect("filesystem", std::move(stdio_transport));
if (!result) { /* handle error */ }

// Tools are now registered in the global ToolRegistry
// Use them via Client::call_tool("mcp.filesystem.read_file", ...)
```

See `src/mcp/client.cpp` and `src/mcp/transport.cpp` for the full implementation.