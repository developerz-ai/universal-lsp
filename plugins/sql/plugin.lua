-- The official SQL plugin. Level: T1+tags.
-- Tables and views are classes, columns fields, functions functions; a
-- statement reads or writes the tables it names (queries/tags.scm, authored
-- here: the grammar ships no tags.scm). The grammar is dialect-neutral
-- (PostgreSQL, MySQL, SQLite, T-SQL subsets); a construct it does not know is
-- an error node, and nothing is extracted from it.
-- Reference: plugins/lua/plugin.lua; every key: docs/plugins/schema.md.
return {
  name = "sql",
  version = "0.1.0",
  engine = ">=0.0",
  description = "SQL (DDL and DML)",

  languages = {
    { id = "sql", extensions = { ".sql" }, aliases = { "postgresql", "mysql", "sqlite" } },
  },

  grammar = { official = "sql" },

  queries = {
    tags = "queries/tags.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },
}
