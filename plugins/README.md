# plugins/

One directory per officially supported language: `plugin.lua` plus its
`queries/*.scm`. Every directory here with a `plugin.lua` is compiled into the
binary at build time (`cmake/EmbedPlugins.cmake`); this README is the only file
left out. A plugin is the single source of its language's extraction rules
(`queries.tags` / `facts` / `locals` / `injections` and the `extraction` table):
analysis compiles them into `ExtractionRules` and holds no per-language data.

One plugin per grammar: `tsx` is `typescript` on the TSX grammar, so the two
(and `javascript`) share most of their files; change them together.

Every language, its level and what its plugin declares:
[`../docs/plugins/languages.md`](../docs/plugins/languages.md), generated from
the registry. The deep (T2) plugins, whose imports resolve with project
semantics and which know frameworks:

| Plugin                    | Imports resolve                       | Frameworks                     |
| ------------------------- | ------------------------------------- | ------------------------------ |
| [c](c/)                   | native (include dirs)                 | —                              |
| [cpp](cpp/)               | native (include dirs, compile db)     | —                              |
| [go](go/)                 | native (go.mod)                       | net/http, Gin                  |
| [java](java/)             | native (package dirs)                 | Spring                         |
| [javascript](javascript/) | native (package.json, jsconfig)       | Express, Next.js (entrypoints) |
| [lua](lua/)               | `imports.resolvers`                   | Lapis                          |
| [python](python/)         | native (packages, relative dots)      | Django, FastAPI, Flask         |
| [ruby](ruby/)             | `imports.resolvers` + native Zeitwerk | Rails                          |
| [rust](rust/)             | native (crates, module files)         | Axum, Actix                    |
| [tsx](tsx/)               | native (tsconfig, package.json)       | Next.js (entrypoints)          |
| [typescript](typescript/) | native (tsconfig, package.json)       | Express, NestJS                |

Every other plugin is T1+tags
([ADR 0005](../docs/architecture/decisions/0005-language-tiers-deep-and-breadth.md)):
a grammar row in `third_party/manifest.json`, `plugin.lua`, queries (upstream's
where it ships them, with attribution) and one golden sample under
`tests/plugins/<id>/`. No C++.

T4 (SCIP-measured accuracy, corpus smoke) is plan 101 slices 10 and 23; until
then no language claims `T2+T4`.

Community plugins do **not** belong here. A plugin is a git repository pinned to a
commit in a project's `ulsp.lock`; no approval and no place in this repo is needed.

How to write one: [`../docs/plugins/authoring.md`](../docs/plugins/authoring.md).
Every key: [`../docs/plugins/schema.md`](../docs/plugins/schema.md).
