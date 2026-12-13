-- The official Erlang plugin. Level: T1+tags. Definitions and references come
-- from queries/tags.scm, authored here (tree-sitter-erlang ships none).
-- -include("x.hrl") resolves from the including file's dir, then include/
-- and src/. Exports are a separate attribute, so visibility is not derived.
-- Every key: docs/plugins/schema.md.
return {
  name = "erlang",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Erlang/OTP (EUnit)",

  languages = {
    {
      id = "erlang",
      extensions = { ".erl", ".hrl", ".escript" },
      filenames = { "rebar.config", "rebar.lock" },
      shebangs = { "escript" },
      aliases = { "erl" },
    },
  },

  grammar = { official = "erlang" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  imports = {
    nodes = { "pp_include" },
    resolvers = {
      { kind = "relative" },
      { kind = "rooted", roots = { "include", "src", "" } },
    },
  },

  test_markers = {
    files = { "test/**/*_tests.erl", "test/**/*_SUITE.erl", "**/*_tests.erl" },
  },

  string_literals = {
    { kind = "env_var", calls = { "os:getenv" } },
  },
}
