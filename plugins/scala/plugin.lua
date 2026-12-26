-- The official Scala plugin. Tier: syntax (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (the grammar's
-- tags.scm, adapted). Imports are read and resolved natively, by package as
-- Java's are (analysis/src/extract/scala_imports.cpp).
-- Every key: docs/plugins/schema.md.
return {
  name = "scala",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Scala 2 and 3",

  languages = {
    { id = "scala", extensions = { ".scala", ".sc", ".sbt" } },
  },

  grammar = { official = "scala" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  extraction = {
    keywords = {
      { token = "private", visibility = "private" },
      { token = "protected", visibility = "protected" },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "override", modifiers = { "override" } },
      { token = "final", modifiers = { "final" } },
      -- `object Till`: what is in it is reached by its name, as a static class's is.
      { token = "object", modifiers = { "static" } },
    },
  },

  receivers = {
    constructors = { "this" }, implicit_self = true, directory_package = true, unseen_names = "package",
  },

  -- A package clause.
  reopened = { kinds = { "module" }, package_files = { "build.sbt", "build.sc" } },

  entrypoints = { functions = { "main" } },

  tests = { files = { "*Test.scala", "*Tests.scala", "*Spec.scala", "*Suite.scala" } },
}
