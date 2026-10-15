# Plugin & Tool Authoring Guide

`freecoder` supports two kinds of plugins:

- **Static plugins** linked into the host and registered with
  `PluginManager::register_static`.
- **Dynamic plugins** shipped as shared libraries (`.so`/`.dylib`/`.dll`) and
  loaded at runtime through the C ABI in `include/freecoder/plugin/abi.h`.

Both implement the same `freecoder::plugin::IPlugin` interface.

## The tool interface

A tool is anything implementing `ITool`. Most tools are built with the
`make_tool` helper:

```cpp
#include "freecoder/plugin/tool.hpp"

auto tool = freecoder::plugin::make_tool(
    freecoder::plugin::ToolDescriptor{
        .id = "math.add",
        .name = "Add",
        .description = "Adds two integers.",
        .input_schema = {
            {"type", "object"},
            {"properties", {{"a", {{"type", "integer"}}},
                            {"b", {{"type", "integer"}}}}},
            {"required", nlohmann::json::array({"a", "b"})},
        },
        .capabilities = {"pure"},
    },
    [](const nlohmann::json& input, freecoder::plugin::ToolContext&)
        -> freecoder::core::Result<freecoder::plugin::ToolResult> {
      const int a = input.at("a").get<int>();
      const int b = input.at("b").get<int>();
      return freecoder::plugin::ToolResult{.output = {{"sum", a + b}}};
    });
```

Rules:

1. `ToolDescriptor::id` must be unique and dotted (e.g. `github.create_issue`).
2. `input_schema` should be a JSON Schema object.
3. Never throw from `invoke`; return an `Error` instead.
4. Poll `ToolContext::is_cancelled()` in long-running work.

## Lifecycle

```
register / dlopen
      │
      ▼
initialize(PluginContext&)   ← register tools, subscribe to events
      │
      ▼
   (engine runs)
      │
      ▼
shutdown()                   ← release resources, idempotent
      │
      ▼
tools removed → dlclose
```

`initialize` is called once, after dependencies are initialized. `shutdown` is
called once, before the plugin's tools are removed and its library unloaded.

> **Invariant:** a plugin's tools are removed *before* its library is
> `dlclose`d. This is enforced by `PluginManager::shutdown_all`. A tool's
> destructor resolves to code in the plugin image, so unloading first would
> crash.

## Declaring dependencies

Set `PluginMetadata::dependencies` to the ids of other plugins you require. The
manager topologically orders initialization and reports a clear error for a
missing dependency or a cycle.

```cpp
static const freecoder::plugin::PluginMetadata meta{
    .id = "dev.example.weather",
    .name = "Weather",
    .version = "0.1.0",
    .author = "example",
    .description = "Adds weather tools.",
    .dependencies = {"dev.example.http"},  // initialized first
};
```

## Writing a dynamic plugin

Your shared library must export exactly one symbol:

```c
const freecoder_plugin_entrypoint* freecoder_plugin_entry(void);
```

The returned `freecoder_plugin_entrypoint` bundles the ABI version, `create`,
`destroy`, and `metadata` function pointers. The host checks `abi_version`
against `FREECODER_PLUGIN_ABI_VERSION` before using anything else.

By convention the opaque `freecoder_plugin_instance*` **is** an `IPlugin*`, so
`create` returns `reinterpret_cast<freecoder_plugin_instance*>(new MyPlugin())`
and `destroy` does the inverse `delete`. See
[`plugins/echo/echo_plugin.cpp`](../plugins/echo/echo_plugin.cpp) for a complete,
buildable example.

> The instance-cast convention requires the plugin and host to agree on the
> `IPlugin` ABI (same compiler/standard library). A future ABI revision may
> introduce a fully C vtable so plugins can be built independently; until then
> keep plugins in-tree or match the toolchain.

### CMake for a plugin

```cmake
add_library(my_plugin MODULE my_plugin.cpp)
set_target_properties(my_plugin PROPERTIES
  PREFIX ""
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(my_plugin PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(my_plugin PRIVATE freecoder::plugin freecoder::core)
```

## Loading plugins

```bash
# CLI: load every module in a directory
freecoder --plugin build/out/lib tools
```

```cpp
// Programmatic
plugin_manager.load_directory("build/out/lib");
plugin_manager.initialize_all();
```

Modules that fail to load (wrong ABI, missing symbol, duplicate id) are logged
and skipped; `load_directory` does not abort the whole batch.

## Listing and invoking

```bash
freecoder --plugin build/out/lib tools
freecoder --plugin build/out/lib call echo.reverse '{"text":"hello"}'
```
