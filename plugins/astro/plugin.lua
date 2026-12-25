-- The official Astro plugin. Tier: syntax. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- A page's definitions, references and imports come from its frontmatter and
-- <script>, analysed as TypeScript (queries/injections.scm); <style> is
-- analysed as CSS or SCSS. tags.scm is authored here (the grammar ships none):
-- markup ids and component tags.
return {
  name = "astro",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Astro pages and components",

  languages = {
    { id = "astro", extensions = { ".astro" } },
  },

  grammar = { official = "astro" },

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
