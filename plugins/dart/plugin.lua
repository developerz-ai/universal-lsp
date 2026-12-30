-- The official Dart plugin. Tier: syntax (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (rewritten from
-- the grammar's tags.scm). A relative import (`import 'src/x.dart'`) resolves
-- below; `dart:` and `package:` URIs name libraries and stay unresolved.
-- Every key: docs/plugins/schema.md.
return {
  name = "dart",
  version = "0.1.0",
  engine = ">=1.0",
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
  receivers = {
    constructors = { "@type" },
    contracts = {
      { of = "Object", members = { "toString" } },
      { of = "Object", members = { "hashCode" } },
      { of = "Object", members = { "noSuchMethod" } },
    },
    implicit_self = true, unseen_names = "candidates",
  },

  extraction = {
    keywords = { { token = "override", modifiers = { "override" } } }, -- of `@override`
    annotations = { "annotation" },
    name_visibility = "underscore_is_private",
  },

  imports = {
    resolvers = {
      { kind = "relative", suffixes = { ".dart" } },
    },
  },

  entrypoints = { files = { "lib/main.dart", "bin/*.dart" }, functions = { "main" } },

  tests = {
    files = { "*_test.dart" },
    given = { { files = { "flutter_test_config.dart" }, to = "below" } },
  },
}
