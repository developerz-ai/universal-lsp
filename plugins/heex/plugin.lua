-- The official HEEx plugin: Phoenix's templates, in files of their own and in a `~H` of an
-- Elixir one (plugins/elixir/queries/injections.scm). Tier: syntax.
-- Reference: plugins/lua/plugin.lua, docs/plugins/authoring.md; every key:
-- docs/plugins/schema.md.
--
-- tags.scm is authored here (the grammar ships none): elements with an `id`, and the function
-- components a template calls. What stands in `{ }` and `<% %>` is analysed as Elixir. A name
-- of a template follows Elixir's rules (analysis/include/analysis/resolve/family.hpp).
return {
  name = "heex",
  version = "0.1.0",
  engine = ">=1.0",
  description = "HEEx (Phoenix templates)",

  languages = {
    { id = "heex", extensions = { ".heex", ".leex", ".eex" }, aliases = { "eex", "leex" } },
  },

  grammar = { official = "heex" },

  queries = {
    tags = "queries/tags.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
    injections = "queries/injections.scm",
  },

  receivers = { unseen_names = "candidates" },
}
