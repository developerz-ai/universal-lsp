-- The official Markdown plugin: detection, and fenced code analysed as the
-- language its info string names. Headings come from the grammar's own
-- tags.scm (analysis/queries/markdown/tags.scm); no `queries.tags` here.
-- Every key: docs/plugins/schema.md.
return {
  name = "markdown",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Markdown (CommonMark, GFM)",

  languages = {
    { id = "markdown", extensions = { ".md", ".markdown" }, aliases = { "md" } },
  },

  grammar = { official = "markdown" },

  queries = {
    highlights = "queries/highlights.scm",
    injections = "queries/injections.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "module" },
}
