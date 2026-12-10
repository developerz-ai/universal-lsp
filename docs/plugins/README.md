# plugins/

One directory per officially supported language, each a `plugin.lua` plus its
query files, compiled into the binary. Community plugins live **outside** this
repository by design — they need no approval and no place here.

| Doc                          | For                                                                    |
| ---------------------------- | ---------------------------------------------------------------------- |
| [authoring.md](authoring.md) | writing a plugin for a new language, tier by tier                      |
| [schema.md](schema.md)       | every `plugin.lua` key (generated from `engine/src/plugin/schema.cpp`) |
| [languages.md](languages.md) | every shipped language and its level (generated from the registry)     |

## Languages

The shipped set, with the level each one declares: [languages.md](languages.md).

Lua is the first official plugin ([`plugins/lua/`](../../plugins/lua/plugin.lua))
and the reference the authoring guide walks through. Depth per language is
declared, not implied: T1+tags or T2+T4
([ADR 0005](../architecture/decisions/0005-language-tiers-deep-and-breadth.md)).

## Distribution

- Official plugins are compiled in: no install step.
- Community plugins are git repositories, **pinned to a full commit** in the
  project's checked-in `ulsp.lock` ([authoring.md](authoring.md#distribution)).
  When you add fetching from git, follow [authoring.md](authoring.md#distribution);
  a community plugin loads from a local directory.
- Because no plugin depends on an external tool, a project's tooling is fully
  reproducible from those pins alone.
- A curated short-name index may come later, purely for discovery. It is not a
  gate and never becomes one.
