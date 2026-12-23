# plugins/

One directory per officially supported language, each a `plugin.lua` plus its
query files, compiled into the binary. Community plugins live **outside** this
repository by design — they need no approval and no place here.

| Doc                                       | For                                                                                |
| ----------------------------------------- | ---------------------------------------------------------------------------------- |
| [authoring.md](authoring.md)              | writing a plugin for a new language, tier by tier                                  |
| [distribution.md](distribution.md)        | installing, pinning and publishing a community plugin (`ulsp plugin`, `ulsp.lock`) |
| [kinds.md](kinds.md)                      | what each construct of each language is, and how a qualified name is spelled       |
| [schema.md](schema.md)                    | every `plugin.lua` key (generated from `engine/src/plugin/schema.cpp`)             |
| [languages.md](languages.md)              | every shipped language and its tier (generated from the registry)                  |
| [examples/](examples/starlark/plugin.lua) | a community plugin outside `plugins/`, loaded by `plugins_community_test`          |

## Languages

The shipped set, each with its tier: [languages.md](languages.md). The tier is what the plugin's
rules reach ([tiers.md](../architecture/tiers.md)), never a claim beside them.

Lua was the first official plugin ([`plugins/lua/`](../../plugins/lua/plugin.lua)), and is the
one the authoring guide walks through.

What a plugin can rely on from one release to the next:
[stability.md](../engine/stability.md#plugins).

## Distribution

- Official plugins are compiled in: no install step.
- Community plugins are git repositories, installed with
  `ulsp plugin install <git-url>[@<ref>]` and **pinned to a full commit and a
  content hash** in the project's checked-in `ulsp.lock`
  ([distribution.md](distribution.md)). The daemon serves each workspace what
  its own `ulsp.lock` pins, beside the official plugins. A complete
  example with its test: [authoring.md](authoring.md#a-community-plugin-end-to-end).
- Because no plugin depends on an external tool, a project's tooling is fully
  reproducible from those pins alone.
- A curated short-name index may come later, purely for discovery. It is not a
  gate and never becomes one.
