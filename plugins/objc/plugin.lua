-- The official Objective-C plugin. Level: T1+tags (ADR 0005): highlights,
-- folds, outline, and definitions/references from queries/tags.scm (authored
-- here: the grammar ships no tags.scm). `.h` belongs to the C plugin, so this
-- one serves implementation files; a quoted #import/#include resolves from
-- the importing file's directory.
-- Every key: docs/plugins/schema.md.
return {
  name = "objc",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Objective-C and Objective-C++",

  languages = {
    { id = "objc", extensions = { ".m", ".mm" }, aliases = { "objective-c", "objectivec", "obj-c" } },
  },

  grammar = { official = "objc" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "linker" },

  extraction = {
    keywords = { { token = "static", modifiers = { "static" } } },
  },

  imports = {
    nodes = { "preproc_include" },
    resolvers = {
      { kind = "relative", suffixes = { ".h" } },
    },
  },

  -- XCTest.
  test_markers = {
    files = { "**/*Tests.m", "**/*Tests.mm", "Tests/**/*.m" },
    function_prefixes = { "test" },
  },

  entrypoints = { files = { "main.m" }, functions = { "main" } },

  string_literals = {
    { kind = "env_var", calls = { "getenv" } },
  },
}
