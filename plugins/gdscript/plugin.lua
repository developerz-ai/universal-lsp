-- The official GDScript plugin (Godot 3 and 4). Tier: syntax (ADR 0005):
-- highlights, folds, outline, and definitions/references from
-- queries/tags.scm. Every query is authored here: the grammar ships none.
-- preload/load/extends with a path name a file.
-- Every key: docs/plugins/schema.md.
return {
  name = "gdscript",
  version = "0.1.0",
  engine = ">=1.0",
  description = "GDScript (Godot)",

  languages = {
    { id = "gdscript", extensions = { ".gd" }, aliases = { "gd", "godot" } },
  },

  grammar = { official = "gdscript" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  -- A bare `helper()` or `count` in a method is the class's own (implicit `self`).
  receivers = { constructors = { "_init" }, implicit_self = true, unseen_names = "candidates" },

  extraction = {
    keywords = { { token = "static", modifiers = { "static" } } },
    name_visibility = "underscore_is_private",
  },

  -- A path relative to the script resolves. "res://weapons/bullet.gd" (the
  -- project root) is extracted and stays unresolved: no table can strip the
  -- scheme, and an official plugin has no callbacks.
  imports = {
    resolvers = {
      { kind = "relative", suffixes = { ".gd" } },
    },
  },
}
