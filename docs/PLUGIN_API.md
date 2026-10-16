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

## Built-in tools

The engine registers a small set of core tools before plugins load:

| Tool         | Purpose                                                    |
| ------------ | ---------------------------------------------------------- |
| `file.read`  | Read a text file.                                          |
| `file.write` | Write a text file; returns a unified `diff` of the change. |
| `file.edit`  | Replace an exact string; returns a unified `diff`.         |
| `file.patch` | Apply a unified diff to the file(s) it names.              |
| `file.list`  | List a directory.                                          |
| `file.glob`  | Find files by glob (`*`, `?`, `**` across directories).    |
| `file.grep`  | Search file contents with a regular expression.            |
| `shell.run`  | Run a command via `/bin/sh` (capability `shell`).          |
| `web.fetch`  | GET a URL, returning text (HTML stripped; capability `net`). |
| `todo.write` | Replace the session todo list (capability `state`).        |
| `todo.read`  | Read the session todo list (capability `state`).           |
| `task`       | Run a nested agent loop (subagent) and return its result.  |
| `core.echo`  | Echo the input (used in tests and smoke checks).           |

`file.write` and `file.edit` compute a unified diff with
`freecoder::core::unified_diff` and include it in the result under `diff`
(alongside `added`/`removed` counts), so a UI can render the change — see the
[diff display](TUI.md#diff-display) in the TUI.

`shell.run` captures combined stdout/stderr, an `exit_code`, and enforces a
`timeout_ms` (the child's process group is killed on timeout); a host capability
policy can gate it via the `shell` capability. `file.glob` and `file.grep` skip
unreadable entries and cap results (`max_results`, default 200).

`file.patch` applies a unified diff (as produced by `file.edit`/`file.write` or a
`git diff`): it parses `---`/`+++` headers and `@@` hunks and matches context
strictly, so a stale hunk fails with `FailedPrecondition` rather than corrupting
a file. `web.fetch` performs an HTTP(S) `GET`, returns the body (optionally
HTML→text), and is gated by the `net` capability.

`todo.write`/`todo.read` share a small session store (in-memory for the process
that registered them); each entry is `{content, status, priority}`. Writing
replaces the whole list and emits a `todo.updated` event on the ambient bus so a
UI can react.

`task` runs a nested agent loop for a self-contained subtask and returns the
subagent's final text (`{result, steps, state}`). It reuses the model and tools
from its `ToolContext`, so it only works inside an agent run; the subagent gets
every tool **except `task`** to avoid unbounded recursion. The `ToolContext`
carries `model` and `tools` for exactly this purpose — the engine populates them
during tool invocation.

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

## Packaging with a manifest

A dynamic plugin can ship a JSON manifest named `<name>.freecoder.plugin` next to
its shared library. The manifest declares identity, the library to load, the
required dependencies and the capabilities the plugin requests:

```json
{
  "id": "dev.freecoder.filetools",
  "name": "File Tools",
  "version": "0.1.0",
  "author": "freecoder",
  "description": "Filesystem tools.",
  "library": "filetools.so",
  "capabilities": ["fs"],
  "dependencies": [
    {"id": "dev.freecoder.base", "version": ">=0.1.0"}
  ]
}
```

- `id` (required) — unique plugin id; should match the id the library reports.
- `version` — SemVer of this plugin (defaults to `0.0.0`).
- `library` — shared object relative to the manifest; defaults to the manifest's
  basename with the platform extension (`filetools.freecoder.plugin` →
  `filetools.so`).
- `capabilities` — tags such as `fs`, `net`, `exec` the plugin needs.
- `dependencies` — required plugins; each is an object `{id, version}`, where a
  bare string means "any version".

Discovery reads manifests first and orders them so dependencies load first. A
plugin whose dependency is missing, or whose version does not satisfy the
constraint, is logged and skipped — discovery never aborts the whole batch.
Shared libraries without a manifest are loaded afterwards, so the manifest is
optional.

## Version constraints

Dependency `version` fields use a small SemVer range syntax:

| Constraint      | Meaning                   |
| --------------- | ------------------------- |
| `>=0.1.0`       | at least 0.1.0            |
| `<2.0.0`        | below 2.0.0               |
| `^1.2.3`        | `>=1.2.3` and `<2.0.0`    |
| `~1.2.3`        | `>=1.2.3` and `<1.3.0`    |
| `>=1.0.0, <2.0` | a range (comma-separated) |
| *(empty)*       | any version               |

## Capability policy

A manifest's `capabilities` are advisory by default, but a host can restrict
them. `PluginManager::set_allowed_capabilities({...})` (or the config key
`plugins.allowed_capabilities`) rejects any manifest that requests a capability
outside the set; an empty set (the default) permits everything.

```cpp
manager.set_allowed_capabilities({"fs", "net"});
```

## Authoring with the C++ SDK

`include/freecoder/plugin/sdk.hpp` provides `PluginBase` and a macro that emit
the boilerplate ABI entry points:

```cpp
#include "freecoder/plugin/sdk.hpp"

class MyPlugin final : public freecoder::plugin::PluginBase {
 public:
  const freecoder::plugin::PluginMetadata& metadata() const noexcept override {
    static const freecoder::plugin::PluginMetadata meta{
        .id = "dev.example.myplugin", .name = "My Plugin", .version = "0.1.0"};
    return meta;
  }
  freecoder::core::Status setup(freecoder::plugin::PluginContext& ctx) override {
    return ctx.tools->add(/* ... */);
  }
};

FREECODER_DEFINE_PLUGIN(MyPlugin, my_plugin)
```

See [`plugins/filetools/filetools.cpp`](../plugins/filetools/filetools.cpp) for a
complete plugin authored this way, shipped with its manifest.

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
