-- The official Haskell plugin. Level: T1+tags. Definitions and references
-- come from queries/tags.scm, authored here (tree-sitter-haskell ships none).
-- `import A.B` resolves to A/B.hs under the conventional source roots; a
-- package's own hs-source-dirs are not read. Data constructors are not
-- definitions yet. Every key: docs/plugins/schema.md.
return {
  name = "haskell",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Haskell (GHC, Hspec)",

  languages = {
    {
      id = "haskell",
      extensions = { ".hs" },
      shebangs = { "runhaskell", "runghc", "stack" },
      aliases = { "hs" },
    },
  },

  grammar = { official = "haskell" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  -- A class's methods are in scope bare in its default definitions.
  receivers = { implicit_self = true, unseen_names = "candidates" },

  imports = {
    nodes = { "import" },
    resolvers = {
      {
        kind = "module",
        separator = ".",
        roots = { "src/", "app/", "lib/", "test/", "" },
        suffixes = { ".hs" },
      },
    },
  },

  test_markers = {
    files = { "test/**/*Spec.hs", "tests/**/*Spec.hs", "**/*Spec.hs" },
    calls = { "describe", "context", "it", "specify" },
  },

  entrypoints = { files = { "app/Main.hs", "Main.hs" }, functions = { "main" } },

  string_literals = {
    { kind = "env_var", calls = { "getEnv", "lookupEnv" } },
  },
}
