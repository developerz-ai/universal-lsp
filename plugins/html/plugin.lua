-- The official HTML plugin. Level: T1+tags. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- tags.scm is authored here (the grammar ships none): elements with an `id`.
-- <script> and <style> bodies are analysed as JavaScript, JSON and CSS by
-- those plugins (queries/injections.scm).
return {
  name = "html",
  version = "0.1.0",
  engine = ">=0.0",
  description = "HTML",

  languages = {
    { id = "html", extensions = { ".html", ".htm", ".xhtml" } },
  },

  grammar = { official = "html" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
    injections = "queries/injections.scm",
  },

  receivers = { unseen_names = "module" },

  -- <script src> and <link rel="stylesheet" href> are URLs: relative to the
  -- page, or to the site root a static server maps `/` to.
  imports = {
    resolvers = {
      { kind = "relative" },
      { kind = "rooted", roots = { "", "public", "static" } },
    },
  },
}
