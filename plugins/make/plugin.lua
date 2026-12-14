-- The official Make plugin. Level: T1+tags.
-- Targets are functions, variables are variables, a prerequisite references
-- its target (queries/tags.scm, authored here: the grammar ships no tags.scm).
-- Recipes are not injected as bash: `$(CC)` and `$@` are Make, not shell.
-- Reference: plugins/lua/plugin.lua; every key: docs/plugins/schema.md.
return {
  name = "make",
  version = "0.1.0",
  engine = ">=0.0",
  description = "GNU Make",

  languages = {
    {
      id = "make",
      extensions = { ".mk", ".mak" },
      filenames = { "Makefile", "makefile", "GNUmakefile" },
      aliases = { "makefile" },
    },
  },

  grammar = { official = "make" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  -- `include x.mk`: beside the including file, then from the workspace root
  -- (where a top-level make runs).
  imports = {
    nodes = { "include_directive" },
    resolvers = {
      { kind = "relative" },
      { kind = "rooted" },
    },
  },
}
