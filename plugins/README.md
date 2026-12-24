# plugins/

One directory per officially supported language: `plugin.lua` plus its
`queries/*.scm`. Every directory here with a `plugin.lua` is compiled into the
binary at build time (`cmake/EmbedPlugins.cmake`); this README is the only file
left out. A plugin is the single source of its language's extraction rules
(`queries.tags` / `facts` / `locals` / `injections` and the `extraction` table):
analysis compiles them into `ExtractionRules` and holds no per-language data.

One plugin per grammar: `tsx` is `typescript` on the TSX grammar, so the two
(and `javascript`) share most of their files; change them together.

Every language, its tier, how its imports resolve and what its plugin declares:
[`../docs/plugins/languages.md`](../docs/plugins/languages.md), generated from
the registry. A plugin at tier `syntax` is a grammar row in `third_party/manifest.json`,
`plugin.lua`, queries (upstream's where it ships them, with attribution) and one golden
sample under `tests/plugins/<id>/`. No C++.

Community plugins do **not** belong here. A plugin is a git repository pinned to a
commit in a project's `ulsp.lock`; no approval and no place in this repo is needed.

How to write one: [`../docs/plugins/authoring.md`](../docs/plugins/authoring.md).
Every key: [`../docs/plugins/schema.md`](../docs/plugins/schema.md).
