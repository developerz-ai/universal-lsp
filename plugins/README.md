# plugins/

One directory per officially supported language: `plugin.lua` plus its
`queries/*.scm`. Every directory here with a `plugin.lua` is compiled into the
binary at build time (`cmake/EmbedPlugins.cmake`); this README is the only file
left out. A plugin is the single source of its language's extraction rules
(`queries.tags` / `facts` / `locals` / `injections` and the `extraction` table):
analysis compiles them into `ExtractionRules` and holds no per-language data.

One plugin per grammar: `tsx` is `typescript` on the TSX grammar, so the two
(and `javascript`) share most of their files; change them together.

| Plugin                    | Level | Imports resolve                       | Frameworks                     |
| ------------------------- | ----- | ------------------------------------- | ------------------------------ |
| [c](c/)                   | T2    | native (include dirs)                 | —                              |
| [cpp](cpp/)               | T2    | native (include dirs, compile db)     | —                              |
| [go](go/)                 | T2    | native (go.mod)                       | net/http, Gin                  |
| [java](java/)             | T2    | native (package dirs)                 | Spring                         |
| [javascript](javascript/) | T2    | native (package.json, jsconfig)       | Express, Next.js (entrypoints) |
| [lua](lua/)               | T2    | `imports.resolvers`                   | Lapis                          |
| [markdown](markdown/)     | T1    | —                                     | —                              |
| [python](python/)         | T2    | native (packages, relative dots)      | Django, FastAPI, Flask         |
| [ruby](ruby/)             | T2    | `imports.resolvers` + native Zeitwerk | Rails                          |
| [rust](rust/)             | T2    | native (crates, module files)         | Axum, Actix                    |
| [tsx](tsx/)               | T2    | native (tsconfig, package.json)       | Next.js (entrypoints)          |
| [typescript](typescript/) | T2    | native (tsconfig, package.json)       | Express, NestJS                |

T4 (SCIP-measured accuracy, corpus smoke) is plan 101 slices 10 and 23; until
then no language claims `T2+T4`.

Community plugins do **not** belong here. A plugin is a git repository pinned to a
commit in a project's `ulsp.lock`; no approval and no place in this repo is needed.

How to write one: [`../docs/plugins/authoring.md`](../docs/plugins/authoring.md).
Every key: [`../docs/plugins/schema.md`](../docs/plugins/schema.md).
