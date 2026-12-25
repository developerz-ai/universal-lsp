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
- **The build analyzes the queries too** (2026-12-25). Compiling a query is 99% tree-sitter's
  analysis of it, a few bits a step that depend on the grammar and the query's text alone:
  0.5 s of CPU for Swift, in every process. `ulsp_analyze_queries` composes each language's
  queries as a process does (`parse/extraction_text`) and writes that analysis, 32 KB for all
  of them, into the binary. A process looks its query up by grammar and hash of the text
  (`parse/analyzed_queries`); one that is not there, an installed plugin's or a structural
  search, is analyzed then and there. It takes a change to tree-sitter's `query.c`, which had
  one already (`cmake/patches/tree-sitter-query.cmake`). This program links the grammars, so it
  is apart from the first one and nothing that only needs the table waits for it.
- **A plugin that does not load fails the build**, naming the plugin and the key. So does
  one that serves anything but its grammar's language, and a grammar with no plugin.
- **At run time a failed load fails the job, not the file** (`core::PluginError` passes the
  extraction job's seam). Recorded as that file's failure it would be cached as a file
  without symbols.

## Consequences

- There is nothing to regenerate by hand: an edited `plugin.lua` rebuilds the table, and
  `plugins_language_table_test` holds the result against the plugins.
- The build runs two programs it just built. Every target we ship is built on its own CPU
  (release.yml); a cross build has to name a `CMAKE_CROSSCOMPILING_EMULATOR` that runs them,
  and configure stops without one (`cmake/CrossBuild.cmake`).
- An edited query is analyzed again as the build goes on, with all the others: 2.5 s of CPU on
  all cores, about 20 times that under a sanitizer. The test suites save far more: each process
  that reads a file of a language paid for its queries.
- An analysis that is missing changes no answer and only costs time. `AnalyzedQueries` holds the
  table against every query a process compiles, `LanguageLoadSteps` counts the steps of loading
  each language, and the Micro gate pins the instructions. `analysis_query_analysis_test` holds a
  recalled analysis against upstream's own.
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
- **A cache of analyses on disk.** The first run of a new user and every CI job pay in full, and
  it is one more file to version and to repair.
- **A faster analysis alone.** Stopping where the outcome is settled and not copying the states
  nobody advanced halves Swift's, and takes a quarter off C++'s and a tenth off TypeScript's.
- **Saving whole rule sets instead of running Lua at all.** A second format for every rule
  table, to save under 1 M instructions per language used.
- **One Lua state for all plugins.** Saves the sandbox set-up (16% of the old load), and gives
  up the isolation between plugins to do it.
