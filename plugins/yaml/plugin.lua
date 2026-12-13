-- The official YAML plugin. Level: T1+tags.
-- Mapping keys are fields, anchors are variables read by their aliases
-- (queries/tags.scm, authored here: the grammar ships no tags.scm). Names
-- under an `env:` mapping are `env_var` literals, so a CI file links to the
-- code that reads them. Reference: plugins/lua/plugin.lua; every key:
-- docs/plugins/schema.md.
return {
  name = "yaml",
  version = "0.1.0",
  engine = ">=0.0",
  description = "YAML 1.2",

  languages = {
    {
      id = "yaml",
      extensions = { ".yaml", ".yml" },
      filenames = { ".clang-format", ".clang-tidy", ".yamllint" },
      aliases = { "yml" },
    },
  },

  grammar = { official = "yaml" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "module" },
}
