-- The official R plugin. Tier: syntax. Definitions and references come from
-- queries/tags.scm (upstream tree-sitter-r, adapted). source("R/x.R") resolves
-- from the project root (R's working directory by convention), then from the
-- sourcing file's dir; library(pkg) names an installed package and stays
-- unresolved. Every key: docs/plugins/schema.md.
return {
  name = "r",
  version = "0.1.0",
  engine = ">=1.0",
  description = "R (testthat)",

  languages = {
    {
      id = "r",
      extensions = { ".r" },
      filenames = { ".Rprofile" },
      shebangs = { "Rscript" },
      aliases = { "rscript" },
    },
  },

  grammar = { official = "r" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  imports = {
    resolvers = {
      { kind = "rooted", roots = { "" } },
      { kind = "relative" },
    },
  },
}
