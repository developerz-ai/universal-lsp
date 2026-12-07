# plugins/

One directory per officially supported language: `plugin.lua` plus its
`queries/*.scm`. Every directory here with a `plugin.lua` is compiled into the
binary at build time (`cmake/EmbedPlugins.cmake`); this README is the only file
left out.

| Plugin      | Level                                                                       |
| ----------- | --------------------------------------------------------------------------- |
| [lua](lua/) | T1+tags today; the reference plugin, promoted to T2+T4 in plan 101 slice 18 |

Community plugins do **not** belong here. A plugin is a git repository pinned to a
commit in a project's `ulsp.lock`; no approval and no place in this repo is needed.

How to write one: [`../docs/plugins/authoring.md`](../docs/plugins/authoring.md).
Every key: [`../docs/plugins/schema.md`](../docs/plugins/schema.md).
