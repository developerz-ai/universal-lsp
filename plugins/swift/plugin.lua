-- The official Swift plugin. Level: T1+tags (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (rewritten from
-- the grammar's tags.scm, whose member patterns tag the enclosing type).
-- `import` names a module, not a file, so imports carry no resolvers.
-- Every key: docs/plugins/schema.md.
return {
  name = "swift",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Swift",

  languages = {
    { id = "swift", extensions = { ".swift" }, shebangs = { "swift" } },
  },

  grammar = { official = "swift" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  extraction = {
    keywords = {
      { token = "public", visibility = "public" },
      { token = "open", visibility = "public" },
      { token = "internal", visibility = "internal" },
      { token = "fileprivate", visibility = "private" },
      { token = "private", visibility = "private" },
      { token = "static", modifiers = { "static" } },
      { token = "final", modifiers = { "final" } },
      { token = "override", modifiers = { "override" } },
    },
  },

  receivers = { implicit_self = true },

  -- XCTest.
  test_markers = {
    files = { "Tests/**/*.swift", "**/*Tests.swift" },
    function_prefixes = { "test" },
  },

  entrypoints = { files = { "main.swift", "Sources/*/main.swift" } },

  string_literals = {
    { kind = "env_var", calls = { "ProcessInfo.processInfo.environment", "getenv" } },
  },
}
