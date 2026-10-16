# Plugin System Analysis

## Current State ✅

### Core Components Implemented

1. **Plugin ABI** (`include/freecoder/plugin/abi.h`)
   - C-compatible entry points: `freecoder_plugin_entry()`
   - Metadata struct with ABI version checking
   - Create/destroy callbacks for plugin lifecycle
   - Version 1.0 (stable)

2. **Plugin SDK** (`include/freecoder/plugin/sdk.hpp`)
   - `PluginBase` class with `setup()` override pattern
   - `FREECODER_DEFINE_PLUGIN` macro for static linking
   - Context management via `PluginContext`

3. **Plugin Manager** (`src/plugin/manager.cpp` + `include/freecoder/plugin/manager.hpp`)
   - Dynamic loading via `dlopen` (`load_library()`)
   - Manifest discovery via `.freecoder.plugin` JSON files
   - Capability policy enforcement
   - Dependency resolution with Kahn's algorithm

4. **Manifest Format** (`.freecoder.plugin`)
   ```json
   {
     "id": "dev.freecoder.filetools",
     "name": "File Tools",
     "version": "0.1.0",
     "author": "freecoder",
     "description": "Filesystem tools",
     "library": "filetools.so",
     "capabilities": ["fs"],
     "dependencies": []
   }
   ```

5. **Capability System**
   - Tags like "fs", "net", "storage", etc.
   - Policy gating via `set_allowed_capabilities()`
   - First-party plugins auto-allowed

### Built-in Plugins (4 tools)
- `fs.read` - Read file
- `fs.write` - Write file
- `fs.list` - List directory
- `fs.exists` - Path existence check

### Built-in Tools (13 total, 9 from first-party pack)
All ship without requiring plugin loading.

## Next Steps 🚧

### Priority 1: Plugin Discovery & Registration
- [ ] Wire `--plugin-dir` in `command_run()` to SDK
- [ ] Register discovered plugins in SDK's ToolRegistry
- [ ] Validate plugin loading in engine startup

### Priority 2: Capability Gating Demo
- [ ] Create a "network" capability plugin
- [ ] Test policy enforcement (block unregistered plugins with sensitive capabilities)

### Priority 3: Third-Party Plugin Support
- [ ] Add example third-party plugin (Python/external)
- [ ] Document manifest format fully
- [ ] Add capability to load from user-specified paths

### Priority 4: Plugin Lifecycle Enhancements
- [ ] Add plugin enable/disable (not just load/unload)
- [ ] Plugin update detection (SemVer constraints)
- [ ] Hot-reload support while engine running

### Priority 5: Testing
- [ ] Unit tests for manifest parsing
- [ ] Integration tests with MockModel
- [ ] Stress test: 50+ plugins, 100+ tools

## Architecture Notes

### Plugin Registration Flow
```
CLI --plugin-dir /path
  ↓
PluginManager::load_directory()
  ↓ (parse manifests, resolve deps)
  ↓
PluginManager::load_manifest_set()
  ↓ (dlopen each library)
  ↓
PluginManager::load_library()
  ↓ (resolve entry points, create instance)
  ↓
PluginManager::register_static()
  ↓
SDK initializes plugins on start()
  ↓
IPlugin::setup()
  ↓
ToolRegistry::add() for each tool
```

### C ABI Contract
- `freecoder_plugin_entry()` → `freecoder_plugin_entrypoint*`
- Three exported symbols per plugin:
  - `[name]_create()` → `freecoder_plugin_instance*`
  - `[name]_destroy(freecoder_plugin_instance*)`
  - `[name]_metadata()` → `const freecoder_plugin_metadata*`

## Verification

```bash
# Test filetools plugin
./build/out/bin/freecoder run --plugin build/out/lib/

# Expected output
freecoder engine started with 2 plugin(s) and 18 tool(s).
running: yes

# Available tools
./build/out/bin/freecoder tools
# Shows 18 tools (13 built-in + 5 from filetools)
```

## Stats
- Commits with plugin work: 5+
- Core plugin headers: ~6 files (abi.h, sdk.hpp, manager.hpp, manifest.hpp, context.hpp, registry.hpp)
- First-party plugins: 2 (echo, filetools)
- Total plugin tools: 5
