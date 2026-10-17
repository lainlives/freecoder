# Plugin API

freecoder's plugin system allows extending the agent with dynamically loaded
tools. Plugins are shared libraries that export a C ABI entry point and register
tools at runtime.

## Plugin structure

```
my_plugin/
├── CMakeLists.txt
├── my_plugin.cpp          # Implements freecoder_plugin_entry
├── my_plugin.hpp          # Optional: tool implementations
└── .freecoder.plugin      # Manifest (JSON)
```

## Manifest (`.freecoder.plugin`)

```json
{
  "id": "com.example.myplugin",
  "name": "My Plugin",
  "version": "1.0.0",
  "author": "Example Corp",
  "description": "Adds custom tools to freecoder",
  "abi_version": "1.0",
  "capabilities": ["fs.read", "net.http"],
  "dependencies": [
    { "id": "dev.freecoder.filetools", "version": ">=0.1.0" }
  ]
}
```

| Field | Required | Description |
|-------|----------|-------------|
| `id` | Yes | Unique dotted identifier (reverse-DNS style) |
| `name` | Yes | Human-readable name |
| `version` | Yes | SemVer version |
| `author` | No | Author name |
| `description` | No | Short description |
| `abi_version` | Yes | Must be `"1.0"` |
| `capabilities` | No | Required capabilities (enforced by policy) |
| `dependencies` | No | Other plugins this depends on |

## C ABI entry point

Every plugin must export `freecoder_plugin_entry` (defined in `plugin/abi.h`):

```cpp
#include "freecoder/plugin/abi.h"

extern "C" FREECODER_PLUGIN_EXPORT
const freecoder_plugin_entry_t* freecoder_plugin_entry(int abi_version) {
    static freecoder_plugin_entry_t entry = {
        .abi_version = 1,
        .create = [](const freecoder_plugin_context_t* ctx) -> void* {
            return new MyPlugin(ctx);
        },
        .destroy = [](void* instance) {
            delete static_cast<MyPlugin*>(instance);
        }
    };
    return &entry;
}
```

The `freecoder_plugin_context_t` provides:
- `config` — plugin-scoped config (from `plugins.<id>` in config)
- `registry` — `ToolRegistry*` to register tools
- `bus` — `EventBus*` for publishing events
- `log` — logger callback

## Writing a plugin (C++ SDK)

The recommended approach uses the C++ SDK (`plugin/sdk.hpp`):

```cpp
// my_plugin.hpp
#include "freecoder/plugin/sdk.hpp"
#include "freecoder/plugin/tool.hpp"

class MyPlugin : public freecoder::plugin::PluginBase {
public:
    void setup(freecoder::plugin::PluginContext& ctx) override {
        // Register a tool
        ctx.registry().add(freecoder::plugin::make_tool(
            freecoder::plugin::ToolDescriptor{
                .id = "myplugin.greet",
                .name = "Greet",
                .description = "Returns a greeting",
                .input_schema = R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"]})"
            },
            [](const freecoder::plugin::ToolContext& ctx, const nlohmann::json& input) {
                auto name = input.value("name", "world");
                return freecoder::plugin::ToolResult::ok({{"message", "Hello, " + name + "!"}});
            }
        ));
    }
};

FREECODER_DEFINE_PLUGIN(MyPlugin)
```

### PluginBase

```cpp
class PluginBase {
public:
    virtual ~PluginBase() = default;
    virtual void setup(PluginContext& ctx) = 0;  // Called after dlopen
};
```

### PluginContext

```cpp
class PluginContext {
public:
    ToolRegistry& registry();      // Register tools
    const Config& config();        // Plugin-scoped config
    EventBus& bus();               // Publish events
    Logger& log();                 // Logging
};
```

### ToolDescriptor

```cpp
struct ToolDescriptor {
    std::string id;           // Unique: "namespace.tool"
    std::string name;         // Display name
    std::string description;  // For help/tooltips
    std::string input_schema; // JSON Schema (Draft 7)
};
```

### ToolContext

Passed to the tool callback:
```cpp
struct ToolContext {
    ToolRegistry& registry;   // Access other tools
    const Config& config;     // Full config
    EventBus& bus;            // Publish events
    CancellationToken cancel; // Check for cancellation
    Logger& log;              // Logging
};
```

### ToolResult

```cpp
struct ToolResult {
    static ToolResult ok(nlohmann::json output);
    static ToolResult err(std::string message, ErrorCode code = ErrorCode::Internal);
    bool ok;
    nlohmann::json output;
    std::string error;
    ErrorCode error_code;
};
```

## Building a plugin

`CMakeLists.txt`:
```cmake
cmake_minimum_required(VERSION 3.20)
project(my_plugin LANGUAGES CXX)

find_package(freecoder REQUIRED)

add_library(my_plugin MODULE my_plugin.cpp)
target_link_libraries(my_plugin PRIVATE freecoder::freecoder_core)
target_include_directories(my_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Install to plugin directory
install(TARGETS my_plugin LIBRARY DESTINATION lib/freecoder/plugins)
install(FILES .freecoder.plugin DESTINATION share/freecoder/plugins)
```

Build:
```bash
cmake -B build -DCMAKE_PREFIX_PATH=/path/to/freecoder/install
cmake --build build
```

## Loading plugins

Plugins are discovered from `plugins.directory` (default: `./plugins` or
`$XDG_DATA_HOME/freecoder/plugins`). Each `.freecoder.plugin` manifest is read,
dependencies resolved, and libraries `dlopen`ed in dependency order.

CLI:
```bash
# Load all plugins from directory
freecoder --plugin ./plugins tools

# Load specific plugin
freecoder --plugin ./plugins/my_plugin.so tools
```

Config:
```jsonc
{
  "plugins": {
    "directory": "~/.local/share/freecoder/plugins"
  }
}
```

## Capability policy

Plugins declare required capabilities in their manifest. The policy (in config)
controls which capabilities are allowed:

```jsonc
{
  "capabilities": {
    "allow": ["fs.read", "fs.write", "net.http", "proc.exec"],
    "deny": ["fs.delete", "proc.kill"]
  }
}
```

If a plugin requires a denied capability, it fails to load.

## Built-in tools

Tools registered directly in `src/plugin/builtin_tools.cpp` (no plugin needed):

| Tool ID | Description |
|---------|-------------|
| `core.echo` | Echo input text |
| `core.reverse` | Reverse a string |
| `core.uuid` | Generate UUID |
| `core.hash` | Hash input (SHA256) |
| `core.base64` | Base64 encode/decode |
| `core.timestamp` | Current timestamp |
| `core.sleep` | Sleep for N milliseconds |
| `core.shell` | Execute shell command (requires `proc.exec`) |
| `web.fetch` | HTTP GET (requires `net.http`) |

## First-party plugins

### `echo` (`plugins/echo/`)

Minimal example plugin with one tool:
- `echo.reverse` — Reverse a string

### `filetools` (`plugins/filetools/`)

File operations (requires `fs.read`, `fs.write`):
- `file.read` — Read file
- `file.write` — Write file
- `file.list` — List directory
- `file.glob` — Glob pattern match

## Debugging plugins

```bash
# Verbose plugin loading
freecoder --plugin ./plugins tools -v

# List loaded plugins with capabilities
freecoder plugins

# Test a plugin tool directly
freecoder --plugin ./plugins call myplugin.greet '{"name": "freecoder"}'
```

## Common pitfalls

| Issue | Solution |
|-------|----------|
| `dlopen` fails | Check `LD_LIBRARY_PATH`; ensure all dependencies are present |
| Tool not registered | Verify `ToolDescriptor.id` is unique; check `setup()` is called |
| Capability denied | Add capability to `capabilities.allow` in config |
| Dependency missing | Ensure dependency plugin is in the same directory |
| ABI mismatch | Rebuild plugin against the same freecoder version |

## Versioning

- **ABI version** (`abi_version` in manifest) — Currently `1.0`. Incompatible changes
  bump this; old plugins will fail to load.
- **Plugin version** (`version` in manifest) — SemVer for the plugin itself.
  Used for dependency resolution.

## Embedding plugins in the main binary

For plugins that should always be available, link them statically and call
their entry point manually:

```cpp
#include "freecoder/plugin/manager.hpp"

extern const freecoder_plugin_entry_t* my_plugin_entry(int);

int main() {
    auto client = freecoder::sdk::Client::create({...});
    auto& mgr = client->plugin_manager();
    
    // Manually load statically-linked plugin
    mgr.load_static("com.example.myplugin", my_plugin_entry);
    
    client->start();
    // ...
}
```

See `plugins/echo/echo_plugin.cpp` for a complete minimal example.