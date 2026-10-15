# Formatting & Linting

All formatting rules are mechanical, driven by `.clang-format` and `.clang-tidy`.
Do not hand-tune whitespace or naming to work around a tool; change the config
instead (and re-format the tree).

## Formatting (`.clang-format`)

- Base style: Google; `ColumnLimit: 100`, 2-space indentation, no tabs.
- Pointers and references align left: `int* value`, `const std::string& name`.
- Braces attached (`BreakBeforeBraces: Attach`); one-line `if`/`for` bodies are
  not allowed (`AllowShortIfStatementsOnASingleLine: Never`).
- Template declarations always break to a new line; C++11 braced-init style.
- Includes are regrouped and sorted case-sensitively.
- No namespace indentation; fix namespace comments.

Run it over the tree with:

```bash
scripts/format.sh
```

## Static analysis (`.clang-tidy`)

Enabled check families: `bugprone-*`, `performance-*`, `modernize-*`,
`readability-*`, `clang-analyzer-*`, `cppcoreguidelines-*` (with the noisy
bounds/varargs/array rules disabled). `bugprone-*` and `clang-analyzer-*`
diagnostics are treated as **errors**.

Naming enforced by `readability-identifier-naming`:

| Identifier               | Rule                          | Example            |
| ------------------------ | ----------------------------- | ------------------ |
| Class / struct / enum    | `CamelCase`                   | `PluginManager`    |
| Function / method        | `snake_case`                  | `load_directory`   |
| Variable / namespace     | `snake_case`                  | `tool_ids`, `core` |
| Private member           | `snake_case` + `_` suffix     | `config_`          |
| `constexpr` variable     | `kCamelCase`                  | `kVersion`         |

Run per-file:

```bash
clang-tidy -p build <file>
```

CI builds set `-DFREECODER_WARNINGS_AS_ERRORS=ON`; keep new code warning-free.

## API conventions (see AGENTS.md)

- `freecoder::core::Result<T>` / `Status` over exceptions on API boundaries.
- `[[nodiscard]]` on fallible or pure functions.
- Public headers under `include/freecoder/` are the stable API surface.
