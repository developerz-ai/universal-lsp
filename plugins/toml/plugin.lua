-- The official TOML plugin. Level: T1+tags.
-- Tables are sections and keys are fields (queries/tags.scm, authored here:
-- the grammar ships no tags.scm). Reference: plugins/lua/plugin.lua;
-- every key: docs/plugins/schema.md.
return {
  name = "toml",
  version = "0.1.0",
  engine = ">=0.0",
  description = "TOML 1.0",

  languages = {
    {
      id = "toml",
      extensions = { ".toml" },
      filenames = { "Cargo.lock", "Pipfile", "poetry.lock", "uv.lock" },
    },
  },

  grammar = { official = "toml" },

  queries = {
    tags = "queries/tags.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "module" },
}
