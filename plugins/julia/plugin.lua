-- The official Julia plugin. Level: T1+tags. Definitions and references come
-- from queries/tags.scm, authored here (tree-sitter-julia ships none).
-- include("file.jl") resolves from the including file's dir; `using` and
-- `import` name packages or modules and are recorded unresolved.
-- Every key: docs/plugins/schema.md.
return {
  name = "julia",
  version = "0.1.0",
  engine = ">=0.0",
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
    calls = { "include" },
    resolvers = { { kind = "relative" } },
  },

  test_markers = {
    files = { "test/**/*.jl" },
    calls = { "@testset" },
  },

  entrypoints = { files = { "test/runtests.jl" } },
}
