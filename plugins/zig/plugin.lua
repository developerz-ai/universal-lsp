-- The official Zig plugin. Level: T1+tags. Definitions and references come
-- from queries/tags.scm, authored here (tree-sitter-zig ships none).
-- @import("file.zig") resolves from the importing file's dir; a package name
-- (@import("std"), a build.zig module) stays unresolved.
-- Every key: docs/plugins/schema.md.
return {
  name = "zig",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Zig",

  languages = {
    { id = "zig", extensions = { ".zig", ".zon" } },
  },

  grammar = { official = "zig" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  -- A container's functions are in scope bare inside it (its fields are not, and are never read bare).
  receivers = { implicit_self = true, unseen_names = "module" },

  extraction = {
    keywords = { { token = "pub", visibility = "public" } },
  },

  imports = {
    calls = { "@import" },
    resolvers = { { kind = "relative" } },
  },

  entrypoints = { files = { "src/main.zig", "build.zig" }, functions = { "main" } },

  string_literals = {
    { kind = "env_var", calls = { "std.posix.getenv" } },
    { kind = "env_var", calls = { "std.process.getEnvVarOwned", "std.process.hasEnvVar" }, argument = 2 },
  },
}
