-- The official Objective-C plugin. Tier: syntax (ADR 0005): highlights,
-- folds, outline, and definitions/references from queries/tags.scm (authored
-- here: the grammar ships no tags.scm). `.h` belongs to the C plugin, so this
-- one serves implementation files; a quoted #import/#include resolves from
-- the importing file's directory.
-- Every key: docs/plugins/schema.md.
return {
  name = "objc",
  version = "0.1.0",
  engine = ">=1.0",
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

  receivers = { unseen_names = "linker", foreign_names = "linked" },

  -- `@implementation Till` and each `@implementation Till (Cash)`. Two apps of one repository
  -- each have an `AppDelegate`, with the same methods.
  reopened = {
    kinds = { "class" },
    apart_by = { "method" },
    package_files = { "CMakeLists.txt", "Package.swift" },
  },

  extraction = {
    keywords = { { token = "static", modifiers = { "static" } } },
  },

  imports = {
    resolvers = {
      { kind = "relative", suffixes = { ".h" } },
    },
  },

  entrypoints = { files = { "main.m" }, functions = { "main" } },
}
