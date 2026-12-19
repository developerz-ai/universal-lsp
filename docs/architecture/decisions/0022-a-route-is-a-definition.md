# 0022 — A route is a definition, captured by the plugin's `facts` query alone

**Status:** Accepted
**Date:** 2026-12-16

## Context

- "What breaks if I change this" ends, in a web service, at the routes it serves.
  Nothing in the graph said which function serves one.
- A plugin could say it twice: a `frameworks[].routes[]` table (calls, method, two
  argument positions) and a `@literal.route` capture. Nothing read either. The table
  cannot say that the handler is the decorated function, a closure, the second link of
  `get(a).post(b)`, or a controller and a word.

## Decision

- A route is a definition row of kind `route`, named `METHOD /path`. What it encloses
  is the list of arguments or the annotation, so references in it, closures included,
  are its own. Search, symbol keys, the outline, saves and the cache treat it as any
  definition; `route → handler` is an ordinary `calls` edge.
- It comes from `@definition.route` and `@route.*` in `facts.scm`, nowhere else. The
  `frameworks` table, and `route` as a `string_literals` kind, are gone from the schema.
- A handler named in the source resolves as any reference does. Only two kinds need a
  row of their own (`FileFacts::routes`): a decorated definition (`resolved`), and an
  action given as a controller and a word (`resolved` when the source names both,
  `heuristic` when a naming convention does).
- A prefix is joined only when the same file states it.
- Rails' `draw` block is read by an interpreter in C++, not by patterns: what a line
  means depends on every `namespace`, `scope` and `resources` around it.

- The patterns of routes are a query of their own (`parse/route_patterns.hpp`), compiled
  when a file first needs it and run only where the text each pattern names
  (`#set! route.text`) occurs. In the one query every file runs through they cost 10.6%
  of an extraction in repositories without a route; apart, 0.05% on 615 such files, and
  130 to 150 million instructions, once, per language whose text sets the compile off.

## Consequences

- Breaking for a plugin that declares `frameworks` or `@literal.route`: it is refused at
  load, with the key named.
- A call inside a route's closure is the route's, no longer the function's that
  registers it; that function `contains` the route.
- A path is the whole one only as far as its file goes. The docs say so; the name does not.

## Alternatives rejected

- **The table drives it.** It would have to grow a pattern language; `facts.scm` is one.
- **A route node beside the definitions, edges synthesized after resolution.** A second
  path through search, saves, the cache and every query, for one kind of symbol.
- **Joining prefixes across files** (`include_router` of an imported router, Django's
  `include`). A router may be mounted twice, or by code not here: later, if asked for.
