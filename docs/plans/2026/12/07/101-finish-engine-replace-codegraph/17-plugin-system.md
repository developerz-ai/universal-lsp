# 17 — Plugin system: Lua 5.4 embedding, rule schema, distribution

> Part of [overview.md](overview.md). Depends on: 06, 07, 09. Blocks: 18, 19, 20.
> Owner agent: `engine-dev` (runtime) + `plugins-dev` (schema docs, examples). Area: `engine/src/plugin/`, `docs/plugins/`, `tests/engine/plugin/`.
> Read first: `docs/plugins/authoring.md` (says "schema will move before phase 3" — this slice moves it).

## Design

- **PUC Lua 5.4** (ADR 0011). One `lua_State` per worker thread holding all plugins;
  states are not thread-safe. RAII `LuaState` handle from 07.
- **Budgets**: `lua_sethook(LUA_MASKCOUNT)` at 10⁵ instructions per callback plus a
  custom `lua_Alloc` cap of 64 MiB per state. On overrun the construct resolves to
  `unknown`, a counter goes up, and the plugin is named in `status` (spec §7).
- **Sandbox**: no `io`, `os` (except `clock`), `package.loadlib`, `debug` or
  `dofile`. `load` is text-only.
- **Rules compile to native structs at load.** Lua runs only for irregular-case
  callbacks, never per node.
- **Plugin manifest** `plugin.lua` holds: name, version, `engine = ">=x.y"`,
  languages (ids, extensions, shebangs, filenames), grammar ref (an official
  vendored id, or a community `.so` path plus ABI range), queries (`tags`, `locals`,
  `highlights`, `folds`, `outline`, `injections`, `textobjects` — Zed/Helix capture
  names reused), and tier tables (scope rules, import rules, type rules, test
  markers, framework/route rules, entrypoints, completion keywords and snippets).
- **Schema validation at load throws `PluginError`** naming the file, the key and the
  fix (fail fast). `ulsp plugin check <dir>` runs the same validation for authors.
- **Distribution** (spec §8): `ulsp.lock` lists `{name, git URL, commit}`.
  `ulsp plugin add <url>@<tag>` fetches through a **native** git smart-HTTP + pack
  reader. That decision is deferred to the git ADR (21). Until then a community
  plugin is a local path or a vendored directory. Official plugins are compiled in
  (embedded), so there is no install step.

## Files

`engine/src/plugin/{lua_state,sandbox,budget,manifest,schema,compile_rules,registry,lockfile}.{hpp,cpp}`;
`docs/plugins/authoring.md` (rewritten: the schema per tier with worked examples);
`docs/plugins/schema.md` (generated from the schema table — a `--check` test keeps
it in sync).

## Tests

- Runaway callback (`while true do end`, deep recursion, a 1 GB string) gives
  `unknown` within budget; the daemon stays responsive (timing assert with the fake clock where possible).
- Sandbox escape attempts (`io.open`, `require "os"`, bytecode `load`) are refused.
- A bad manifest gives an error message naming the key (golden).
- Several plugins in one workspace each stay scoped to their file types.
- Example community plugin `tests/engine/plugin/fixtures/toy-lang/` loads from a path (spec phase 13).

## Done when

- `plugins/lua/` (the first official plugin) loads through this system end-to-end; authoring docs let a new language reach T1+tags with no C++.
