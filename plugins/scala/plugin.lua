-- The official Scala plugin. Level: T1+tags (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (the grammar's
-- tags.scm, adapted). `import` names a package member, not a file, and the
-- grammar has no node for the whole path: no import facts.
-- Every key: docs/plugins/schema.md.
return {
  name = "scala",
  version = "0.1.0",
  engine = ">=0.0",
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

  receivers = { implicit_self = true, unseen_names = "candidates" },

  -- ScalaTest / MUnit.
  test_markers = {
    files = { "src/test/**/*.scala", "**/*Spec.scala", "**/*Suite.scala", "**/*Test.scala" },
    calls = { "test", "it", "describe" },
  },

  entrypoints = { functions = { "main" } },

  string_literals = {
    { kind = "env_var", calls = { "sys.env", "sys.env.get", "sys.env.getOrElse", "System.getenv" } },
  },
}
