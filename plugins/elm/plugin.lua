-- The official Elm plugin. Level: T1+tags. Definitions and references come
-- from queries/tags.scm (upstream tree-sitter-elm, adapted). `import A.B`
-- resolves to A/B.elm under src/ (the default source-directories of elm.json,
-- which is not read) and tests/. Every key: docs/plugins/schema.md.
return {
  name = "elm",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Elm 0.19 (elm-test)",

  languages = {
    { id = "elm", extensions = { ".elm" } },
  },

  grammar = { official = "elm" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  imports = {
    nodes = { "import_clause" },
    resolvers = {
      { kind = "module", separator = ".", roots = { "src/", "tests/", "" }, suffixes = { ".elm" } },
    },
  },

  test_markers = {
    files = { "tests/**/*.elm" },
    calls = { "describe", "test", "fuzz", "todo" },
  },

  entrypoints = { files = { "src/Main.elm" }, functions = { "main" } },
}
