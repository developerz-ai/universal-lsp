-- The official JSON plugin. Level: T1+tags. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- tags.scm is authored here (the grammar ships none): object keys, nested ones
-- qualified by their parents (`scripts.build`). The grammar accepts comments,
-- so `.jsonc` is served too; a trailing comma parses with an error.
return {
  name = "json",
  version = "0.1.0",
  engine = ">=0.0",
  description = "JSON, JSON with comments",

  languages = {
    { id = "json", extensions = { ".json", ".jsonc" }, aliases = { "jsonc" } },
  },

  grammar = { official = "json" },

  queries = {
    tags = "queries/tags.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "module" },
}
