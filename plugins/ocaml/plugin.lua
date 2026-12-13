-- The official OCaml plugin. Level: T1+tags. Definitions and references come
-- from queries/tags.scm (upstream tree-sitter-ocaml, adapted). Implementation
-- files only: `.mli` is a separate grammar the engine does not ship. `open Foo`
-- is recorded as an import but not resolved: module name to file is dune's
-- mapping (capitalisation, wrapped libraries), which no resolver table states.
-- Every key: docs/plugins/schema.md.
return {
  name = "ocaml",
  version = "0.1.0",
  engine = ">=0.0",
  description = "OCaml (implementation files)",

  languages = {
    { id = "ocaml", extensions = { ".ml" }, shebangs = { "ocaml", "ocamlrun" }, aliases = { "ml" } },
  },

  grammar = { official = "ocaml" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  test_markers = {
    files = { "test/**/*.ml", "tests/**/*.ml" },
  },

  entrypoints = { files = { "bin/*.ml" } },

  string_literals = {
    { kind = "env_var", calls = { "Sys.getenv", "Sys.getenv_opt" } },
  },
}
