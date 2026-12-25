-- The official Scala plugin. Tier: syntax (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (the grammar's
-- tags.scm, adapted). `import` names a package member, not a file, and the
-- grammar has no node for the whole path: no import facts.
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
    },
  },

  receivers = { constructors = { "this" }, implicit_self = true, unseen_names = "candidates" },

  -- A package clause.
  reopened = { kinds = { "module" }, package_files = { "build.sbt", "build.sc" } },

  entrypoints = { functions = { "main" } },

  tests = { files = { "*Test.scala", "*Tests.scala", "*Spec.scala", "*Suite.scala" } },
}
