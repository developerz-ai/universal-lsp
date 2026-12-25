-- The official Svelte plugin. Tier: syntax. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- A component's definitions, references and imports come from its <script>,
-- analysed as JavaScript or TypeScript (queries/injections.scm); <style> is
-- analysed as CSS or SCSS, and markup expressions as JavaScript. tags.scm is
-- authored here (the grammar ships none): markup ids and component tags.
return {
  name = "svelte",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Svelte components",

  languages = {
    { id = "svelte", extensions = { ".svelte" } },
  },

  grammar = { official = "svelte" },

  queries = {
    tags = "queries/tags.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
    injections = "queries/injections.scm",
  },

  receivers = {
    constructors = { "constructor" },
    unseen_names = "es_module",
    callable_fields = true,
    globals = {
      "Array", "ArrayBuffer", "Atomics", "BigInt", "Boolean", "Buffer", "Bun", "DataView", "Date",
      "Deno", "Error", "Function", "Intl", "JSON", "Map", "Math", "Number", "Object", "Promise",
      "Proxy", "RangeError", "ReadonlyArray", "ReadonlyMap", "ReadonlySet", "Reflect", "RegExp",
      "Set", "String", "Symbol", "TypeError", "URL", "URLSearchParams", "WeakMap", "WeakRef",
      "WeakSet", "console", "crypto", "document", "localStorage", "navigator", "performance",
      "process", "sessionStorage",
    },
  },
}
