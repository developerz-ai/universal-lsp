-- The official Kotlin plugin. Level: T1+tags (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (authored here:
-- fwcd/tree-sitter-kotlin ships no tags.scm). `import` names a package member,
-- not a file, so imports carry no resolvers.
-- Every key: docs/plugins/schema.md.
return {
  name = "kotlin",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Kotlin",

  languages = {
    { id = "kotlin", extensions = { ".kt", ".kts" }, aliases = { "kt" } },
  },

  grammar = { official = "kotlin" },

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
      { token = "protected", visibility = "protected" },
      { token = "private", visibility = "private" },
      { token = "internal", visibility = "internal" },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "override", modifiers = { "override" } },
      { token = "suspend", modifiers = { "async" } },
      { token = "const", modifiers = { "const" } },
    },
  },

  receivers = { implicit_self = true, directory_package = true },

  -- JUnit / kotlin.test.
  test_markers = {
    files = { "src/test/**/*.kt", "**/src/*Test/**/*.kt", "**/*Test.kt" },
    annotations = { "Test", "ParameterizedTest" },
  },

  entrypoints = { functions = { "main" } },

  string_literals = {
    { kind = "env_var", calls = { "System.getenv" } },
  },
}
