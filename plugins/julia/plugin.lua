-- The official Julia plugin. Tier: syntax. Definitions and references come
-- from queries/tags.scm, authored here (tree-sitter-julia ships none).
-- include("file.jl") resolves from the including file's dir; `using` and
-- `import` name packages or modules and are recorded unresolved.
-- Every key: docs/plugins/schema.md.
return {
  name = "julia",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Julia (Test stdlib)",

  languages = {
    { id = "julia", extensions = { ".jl" }, shebangs = { "julia" }, aliases = { "jl" } },
  },

  grammar = { official = "julia" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  imports = {
    resolvers = { { kind = "relative" } },
  },

  entrypoints = { files = { "test/runtests.jl" } },

  tests = { files = { "runtests.jl", "test_*.jl", "*_test.jl", "*_tests.jl" } },
}
