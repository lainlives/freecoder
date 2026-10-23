# Port Plan

This document tracks the multi-phase roadmap for freecoder, from initial
infrastructure to a production-ready agent runtime.

## Phase 0 — Foundation ✅ (Complete)

**Goal:** Build system, core primitives, plugin API, SDK façade, example plugin,
passing test suite.

| Task | Status |
|------|--------|
| CMake 3.20+ with presets (debug/release/asan) | ✅ |
| C++23, Ninja, deps: nlohmann_json, fmt, spdlog, GTest | ✅ |
| Core: Error/Result, EventBus, Config, Log, Scheduler, Future, Cancellation | ✅ |
| Plugin ABI (C, stable), SDK (C++), PluginManager, ToolRegistry | ✅ |
| Example plugin: `echo` (1 tool) | ✅ |
| CLI: `freecoder tools`, `freecoder call`, `freecoder agent` | ✅ |
| Unit tests (GoogleTest) | ✅ (230+ tests) |
| `scripts/build.sh`, `scripts/test.sh`, `scripts/format.sh` | ✅ |
| clang-format + clang-tidy integration | ✅ |

## Phase 1 — Async Runtime & Agent Loop ✅ (Complete)

**Goal:** Async primitives, agent state machine, session persistence.

| Task | Status |
|------|--------|
| Scheduler: fixed thread pool, task submission | ✅ |
| Future/Promise: `Result<T>`, `Status`, cancellation support | ✅ |
| CancellationToken + CallbackHandle | ✅ |
| Agent loop: turn-based state machine, step budget, timeouts | ✅ |
| Message model: User/Assistant/Tool roles, token accounting | ✅ |
| Model provider abstraction (interface + factory) | ✅ |
| SQLite session store: persist, resume, list, context window | ✅ |
| CLI: `--session`, `--session-db`, `sessions` command | ✅ |

## Phase 2 — Model Providers ✅ (Complete)

**Goal:** OpenAI-compatible, Anthropic, model registry with fallbacks.

| Task | Status |
|------|--------|
| OpenAI-compatible provider (llama-server, OpenRouter, OpenAI) | ✅ |
| Anthropic Messages API provider | ✅ |
| SSE streaming for both | ✅ |
| ModelRegistry: metadata, capabilities, pricing, context window | ✅ |
| Automatic fallback chain on provider errors | ✅ |
| CLI: `--provider`, `--endpoint`, `--model`, `freecoder models` | ✅ |
| In-process llama.cpp provider (ggml) | ✅ (optional, `FREECODER_ENABLE_LLAMA`) |

## Phase 3 — Transports & Integrations ✅ (Complete)

**Goal:** HTTP server, client/server mode, MCP client, GitHub integration, TUI.

| Task | Status |
|------|--------|
| HTTP server: REST API + SSE events | ✅ |
| Client mode: `--server URL` for all CLI commands | ✅ |
| Bearer token auth | ✅ |
| MCP client: stdio + Streamable HTTP, tool bridging | ✅ |
| GitHub App: OAuth device flow, ~50 REST tools | ✅ |
| TUI: local + remote backends, chat view, tool panel, sessions | ✅ |
| Pinned context: session metadata → request injection, `/pinned` | ✅ |
| Double-Escape cancellation | ✅ |

## Phase 4 — Plugin Ecosystem 🚧 (In Progress)

**Goal:** Complete plugin authoring story, capability policy, first-party packs.

| Task | Status |
|------|--------|
| `.freecoder.plugin` manifest format | ✅ |
| C++ authoring SDK (`plugin/sdk.hpp`) | ✅ |
| Capability policy (allow/deny) | ✅ |
| First-party plugins: `echo`, `filetools` | ✅ |
| Plugin dependency resolution (Kahn's algorithm) | ✅ |
| Python SDK | ⬜ |
| Go SDK | ⬜ |
| Rust SDK | ⬜ |
| Out-of-process plugin sandboxing (wasm/process isolation) | ⬜ |
| More tool packs: `gittools`, `dbtools`, `webtools` | ⬜ |
| Plugin marketplace / registry | ⬜ |

## Phase 5 — Server IDE & Production Hardening ⬜ (Planned)

**Goal:** Full server-side IDE integration, observability, multi-tenancy.

| Task | Status |
|------|--------|
| WebSocket transport for real-time IDE sync | ⬜ |
| Language Server Protocol (LSP) bridge | ⬜ |
| Multi-user / multi-project isolation | ⬜ |
| OpenTelemetry / Prometheus metrics | ⬜ |
| Structured audit logging | ⬜ |
| Rate limiting, quotas | ⬜ |
| Kubernetes deployment manifests | ⬜ |
| Configuration validation + migration | ⬜ |

## Phase 6 — Advanced Agent Capabilities ⬜ (Future)

**Goal:** Richer agent behaviors, planning, memory.

| Task | Status |
|------|--------|
| Hierarchical task planning | ⬜ |
| Long-term memory (vector store) | ⬜ |
| Codebase indexing / semantic search | ⬜ |
| Multi-agent orchestration | ⬜ |
| Custom tool generation (agent writes tools) | ⬜ |

## Versioning & Releases

| Version | Target | Notes |
|---------|--------|-------|
| 0.1.0 | Phase 0-1 | Core runtime, agent loop, sessions |
| 0.2.0 | Phase 2 | Providers, registry, fallbacks |
| 0.3.0 | Phase 3 | Server, MCP, GitHub, TUI |
| 0.4.0 | Phase 4 | Plugin SDK, policy, tool packs |
| 1.0.0 | Phase 5 | Production hardening, IDE |

## Compatibility Policy

- **ABI (plugin)**: Stable within major version. `abi_version` in manifest.
- **REST API**: Versioned in path (`/v1/`). Non-breaking additions only.
- **Config**: New keys added with defaults; never removed without deprecation.
- **CLI**: Flags added; behavior changes behind new flags.

## Testing Strategy

- **Unit**: GoogleTest for each module (`freecoder_tests`).
- **Integration**: CLI round-trips, server + client, plugin loading.
- **Contract**: Provider API compatibility (recorded HTTP fixtures).
- **E2E**: Agent conversations with mock/real providers.
- **Fuzzing**: Input validation for tools, config, network.
- **Sanitizers**: ASan/UBSan in CI (`asan` preset).

## Dependencies

| Dependency | Version | Purpose | Optional |
|------------|---------|---------|----------|
| CMake | 3.20+ | Build | No |
| C++ compiler | C++23 | Build | No |
| Ninja | 1.11+ | Build | No |
| nlohmann_json | 3.11+ | JSON | No |
| fmt | 10+ | Formatting | No |
| spdlog | 1.12+ | Logging | No |
| GTest | 1.14+ | Testing | No |
| OpenSSL | 3.0+ | HTTPS, certs | Yes |
| libcurl | 8.0+ | HTTP client | Yes |
| SQLite3 | 3.40+ | Sessions | Yes |
| ggml/llama.cpp | main | Local LLM | Yes |

## CI/CD

- GitHub Actions: Linux (GCC, Clang), macOS, Windows (MSVC)
- Presets tested: `debug`, `release`, `asan`
- ROCm/HIP build tested on AMD GPU runner
- `FREECODER_WARNINGS_AS_ERRORS=ON` for release builds
- clang-tidy `bugprone-*`, `clang-analyzer-*` on PRs

## Documentation Targets

All `docs/*.md` files referenced in README must exist and be current:
- `ARCHITECTURE.md` — system overview
- `PLUGIN_API.md` — plugin authoring guide
- `PROVIDERS.md` — model provider config
- `SERVER.md` — HTTP server + client mode
- `MCP.md` — MCP client usage
- `GITHUB.md` — GitHub integration
- `TUI.md` — terminal UI guide
- `PORT_PLAN.md` — this file

## Current Status Summary (v0.3.0)

**Complete:** Phases 0, 1, 2, 3
**In Progress:** Phase 4 (C++ SDK, manifests, policy, first-party plugins done; language SDKs, sandboxing, more packs pending)
**Next:** Phase 4 completion → Phase 5

## Contributing

See `AGENTS.md` for build/test/lint commands, code conventions, and commit style.