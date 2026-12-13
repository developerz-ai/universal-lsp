-- The official CSS plugin. Level: T1+tags. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- tags.scm is authored here (the grammar ships none): class and id selectors,
-- custom properties and @keyframes are the names a stylesheet defines.
return {
  name = "css",
  version = "0.1.0",
  engine = ">=0.0",
  description = "CSS",

  languages = {
    { id = "css", extensions = { ".css" } },
  },

  grammar = { official = "css" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  -- @import "x.css" is a URL relative to the importing stylesheet.
  imports = {
    nodes = { "import_statement" },
    resolvers = {
      { kind = "relative" },
    },
  },
}
