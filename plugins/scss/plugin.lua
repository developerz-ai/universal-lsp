-- The official SCSS plugin. Level: T1+tags. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- tags.scm and highlights.scm are the plugin's own: the grammar ships no
-- tags.scm, and its highlights.scm does not compile. The grammar predates the
-- Sass module system: `!default`, `math.div(...)` and `@extend %placeholder`
-- parse with errors, and what sits inside an error yields nothing.
return {
  name = "scss",
  version = "0.1.0",
  engine = ">=0.0",
  description = "SCSS (Sass, SCSS syntax)",

  languages = {
    { id = "scss", extensions = { ".scss" } },
  },

  grammar = { official = "scss" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  -- @use "theme/colors" names theme/colors.scss or theme/colors/_index.scss,
  -- from the importing file's directory. The partial spelling,
  -- theme/_colors.scss, puts `_` before the last path segment: no `suffixes`
  -- entry says that, so a partial stays unresolved. `sass:math` is built in
  -- and names no file.
  imports = {
    nodes = { "use_statement", "forward_statement", "import_statement" },
    resolvers = {
      { kind = "relative", suffixes = { ".scss", "/_index.scss" } },
    },
  },
}
