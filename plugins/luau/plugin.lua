-- The official Luau plugin (Roblox, Lune). Level: T1+tags (ADR 0005):
-- highlights, folds, outline, and definitions/references from
-- queries/tags.scm (authored here: the grammar ships no tags.scm). `.lua`
-- belongs to the Lua plugin; this one serves `.luau`. A string require
-- (`require("./money")`) resolves from the requiring file's directory.
-- Every key: docs/plugins/schema.md.
return {
  name = "luau",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Luau",

  languages = {
    { id = "luau", extensions = { ".luau" }, shebangs = { "luau", "lune" } },
  },

  grammar = { official = "luau" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "module" },

  extraction = {
    keywords = {
      { token = "local", visibility = "private" },
      { token = "export", modifiers = { "export" } },
    },
  },

  imports = {
    calls = { "require" },
    resolvers = {
      { kind = "relative", suffixes = { ".luau", ".lua", "/init.luau", "/init.lua" } },
    },
  },

  -- TestEZ / jest-lua.
  test_markers = {
    files = { "**/*.spec.luau", "**/*.test.luau", "tests/**/*.luau" },
    calls = { "describe", "it", "test" },
  },
}
