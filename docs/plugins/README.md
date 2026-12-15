# plugins/

One directory per officially supported language, each a `plugin.lua` plus its
query files, compiled into the binary. Community plugins live **outside** this
repository by design — they need no approval and no place here.

| Doc                                       | For                                                                                |
| ----------------------------------------- | ---------------------------------------------------------------------------------- |
| [authoring.md](authoring.md)              | writing a plugin for a new language, tier by tier                                  |
| [distribution.md](distribution.md)        | installing, pinning and publishing a community plugin (`ulsp plugin`, `ulsp.lock`) |
| [schema.md](schema.md)                    | every `plugin.lua` key (generated from `engine/src/plugin/schema.cpp`)             |
| [languages.md](languages.md)              | every shipped language and its level (generated from the registry)                 |
| [examples/](examples/starlark/plugin.lua) | a community plugin outside `plugins/`, loaded by `plugins_community_test`          |

## Languages

The shipped set, with the level each one declares: [languages.md](languages.md).

Lua is the first official plugin ([`plugins/lua/`](../../plugins/lua/plugin.lua))
and the reference the authoring guide walks through. Depth per language is
declared, not implied: T1+tags or T2+T4
([ADR 0005](../architecture/decisions/0005-language-tiers-deep-and-breadth.md)).

## Distribution

- Official plugins are compiled in: no install step.
- Community plugins are git repositories, installed with
  `ulsp plugin install <git-url>[@<ref>]` and **pinned to a full commit and a
  content hash** in the project's checked-in `ulsp.lock`
  ([distribution.md](distribution.md)). As of 2026-12-14 the daemon still serves
  the official plugins only: an installed plugin is validated and loads through
  `plugin::load_locked_plugins`, and does not yet change an answer. A complete
  example with its test: [authoring.md](authoring.md#a-community-plugin-end-to-end).
- Because no plugin depends on an external tool, a project's tooling is fully
  reproducible from those pins alone.
- A curated short-name index may come later, purely for discovery. It is not a
  gate and never becomes one.
