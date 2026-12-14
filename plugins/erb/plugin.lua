-- The official ERB plugin (embedded Ruby templates). Level: T1+tags.
-- Reference: plugins/lua/plugin.lua, docs/plugins/authoring.md; every key:
-- docs/plugins/schema.md.
--
-- The grammar is tree-sitter-embedded-template, compiled in under the id
-- `erb`. A template defines nothing itself (queries/tags.scm is empty on
-- purpose): its directives are analysed as Ruby and the text around them as
-- HTML (queries/injections.scm). EJS shares the grammar but injects
-- JavaScript; one language id cannot do both, so `.ejs` is not claimed here.
return {
  name = "erb",
  version = "0.1.0",
  engine = ">=0.0",
  description = "ERB (embedded Ruby templates)",

  languages = {
    { id = "erb", extensions = { ".erb" }, aliases = { "eruby" } },
  },

  grammar = { official = "erb" },

  queries = {
    tags = "queries/tags.scm",
    highlights = "queries/highlights.scm",
    outline = "queries/outline.scm",
    injections = "queries/injections.scm",
  },

  receivers = { unseen_names = "candidates" },
}
