# 0021 — An official plugin loads on first use; the build writes down what is needed before

**Status:** Accepted
**Date:** 2026-12-16

## Context

- `LanguageRegistry::builtin()` ran every official plugin's Lua, all 52, before the
  first answer of any process that opened a workspace: 35% of a warm CLI `search`
  ([performance.md](../../engine/performance.md)). A repository uses one to ten.
- What such a process needs of a language it never parses is small: how its files are
  named, its extractor version (a warm start compares them all, a checkpoint records them
  all) and its LSP tier.
- The extractor version hashes the plugin's rules. Every byte of it has to stay as it is,
  or every cached file of every user is extracted again.

## Decision

- **The build runs the plugins, once.** `ulsp_language_table`, a program of our own linked
  to the plugin loader alone (`ulsp_plugin`), loads each official plugin and writes
  `language_table.inc`: detection, query file names, whether there are type rules, and the
  text of the rules that the extractor version hashes (`extract::rules_fingerprint`). The
  version itself is still computed at run time: it also covers the engine version and the
  grammar's metadata.
- **A plugin loads when its language's rules are first read** (`official_language`), once,
  under a lock of its own; the extraction rules, import and entry point tables, type
  rules and completion table come from that one load. Queries still compile on first use,
  from the query files, without the plugin.
- **A plugin that does not load fails the build**, naming the plugin and the key. So does
  one that serves anything but its grammar's language, and a grammar with no plugin.
- **At run time a failed load fails the job, not the file** (`core::PluginError` passes the
  extraction job's seam). Recorded as that file's failure it would be cached as a file
  without symbols.

## Consequences

- There is nothing to regenerate by hand: an edited `plugin.lua` rebuilds the table, and
  `plugins_language_table_test` holds the result against the plugins.
- The build runs a program it just built. Every target we ship is built on its own CPU
  (release.yml); a cross build has to name a `CMAKE_CROSSCOMPILING_EMULATOR` that runs it,
  and configure stops without one (`cmake/CrossBuild.cmake`).
- Whatever else a process must know of every language before using it belongs in
  `OfficialRow`. Calling `spec()` or `rules()` on every language loads every plugin again;
  `engine_lazy_languages_test` counts the loads.

## Alternatives rejected

- **A checked-in table with a test that compares it.** Every plugin edit would need a
  second command and a second build, every two branches that touch plugins would
  conflict in it, and between the edit and the command the binary answers from
  the old rules.
- **The finished extractor version in the table.** Needs the grammars linked into the build
  program, 60 parsers compiled before the static analysis job can start.
- **Saving whole rule sets instead of running Lua at all.** A second format for every rule
  table, to save under 1 M instructions per language used.
- **One Lua state for all plugins.** Saves the sandbox set-up (16% of the old load), and gives
  up the isolation between plugins to do it.
