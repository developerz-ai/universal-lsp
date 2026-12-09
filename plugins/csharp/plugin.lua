-- The official C# plugin. Level: T1+tags (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (the grammar's
-- tags.scm, widened to structs, enums, records, properties and constructors).
-- `using` names a namespace, not a file, so imports carry no resolvers.
-- Every key: docs/plugins/schema.md.
return {
  name = "csharp",
  version = "0.1.0",
  engine = ">=0.0",
  description = "C#",

  languages = {
    { id = "csharp", extensions = { ".cs", ".csx" }, aliases = { "cs" } },
  },

  grammar = { official = "csharp" },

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
      { token = "static", modifiers = { "static" } },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "async", modifiers = { "async" } },
      { token = "override", modifiers = { "override" } },
      { token = "virtual", modifiers = { "virtual" } },
      { token = "sealed", modifiers = { "final" } },
      { token = "readonly", modifiers = { "readonly" } },
      { token = "const", modifiers = { "const" } },
    },
  },

  receivers = { declarations = "type_name", implicit_self = true },

  -- xUnit, NUnit, MSTest.
  test_markers = {
    files = { "**/*Tests.cs", "**/*Test.cs", "tests/**/*.cs", "test/**/*.cs" },
    annotations = { "Fact", "Theory", "Test", "TestCase", "TestMethod" },
  },

  entrypoints = { files = { "Program.cs" }, functions = { "Main" } },

  string_literals = {
    { kind = "env_var", calls = { "Environment.GetEnvironmentVariable" } },
  },
}
