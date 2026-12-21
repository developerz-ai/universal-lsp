-- The official Dart plugin. Level: T1+tags (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (rewritten from
-- the grammar's tags.scm). A relative import (`import 'src/x.dart'`) resolves
-- below; `dart:` and `package:` URIs name libraries and stay unresolved.
-- Every key: docs/plugins/schema.md.
return {
  name = "dart",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Dart (Flutter)",

  languages = {
    { id = "dart", extensions = { ".dart" }, shebangs = { "dart" } },
  },

  grammar = { official = "dart" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  -- A bare `helper()` in a method is `this.helper()`.
  receivers = { implicit_self = true, unseen_names = "candidates" },

  extraction = { name_visibility = "underscore_is_private" },

  imports = {
    nodes = { "library_import", "library_export" },
    resolvers = {
      { kind = "relative", suffixes = { ".dart" } },
    },
  },

  -- package:test / flutter_test.
  test_markers = {
    files = { "test/**/*_test.dart", "integration_test/**/*_test.dart" },
    calls = { "group", "test", "testWidgets" },
  },

  entrypoints = { files = { "lib/main.dart", "bin/*.dart" }, functions = { "main" } },

  string_literals = {
    { kind = "env_var", calls = { "Platform.environment" } },
  },
}
