-- The official Nix plugin. Level: T1+tags.
-- An attribute binding is a field, or a function when its value is one;
-- applications are calls (queries/tags.scm, from the grammar's own, adapted).
-- Reference: plugins/lua/plugin.lua; every key: docs/plugins/schema.md.
return {
  name = "nix",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Nix expressions and flakes",

  languages = {
    { id = "nix", extensions = { ".nix" } },
  },

  grammar = { official = "nix" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "module" },

  -- import ./x.nix is that file; import ./dir is dir/default.nix. Both are
  -- relative to the importing file.
  imports = {
    calls = { "import", "callPackage" },
    resolvers = {
      { kind = "relative" },
      { kind = "relative", suffixes = { "/default.nix" } },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "builtins.getEnv" } },
  },
}
