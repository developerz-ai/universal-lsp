-- The official GraphQL plugin. Level: T1+tags.
-- Schema types, fields, operations and fragments (queries/tags.scm, authored
-- here: the grammar ships no tags.scm). `#import "./x.graphql"` is a comment
-- convention of some tools, not the language: no `imports`.
-- Reference: plugins/lua/plugin.lua; every key: docs/plugins/schema.md.
return {
  name = "graphql",
  version = "0.1.0",
  engine = ">=0.0",
  description = "GraphQL schemas and operations",

  languages = {
    { id = "graphql", extensions = { ".graphql", ".gql", ".graphqls" }, aliases = { "gql" } },
  },

  grammar = { official = "graphql" },

  queries = {
    tags = "queries/tags.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "workspace" },
}
