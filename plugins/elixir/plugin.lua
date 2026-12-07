-- The official Elixir plugin. Level: T1+tags. Definitions and references come
-- from queries/tags.scm (upstream tree-sitter-elixir, adapted): Elixir defines
-- everything through calls (defmodule, def, defmacro), matched by callee name.
-- `alias`/`import`/`use` name modules, not files, so no `imports` table.
-- Every key: docs/plugins/schema.md.
return {
  name = "elixir",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Elixir (Mix, ExUnit)",

  languages = {
    {
      id = "elixir",
      extensions = { ".ex", ".exs" },
      filenames = { "mix.lock" },
      shebangs = { "elixir" },
      aliases = { "ex", "exs" },
    },
  },

  grammar = { official = "elixir" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  extraction = {
    keywords = {
      { token = "defp", visibility = "private" },
      { token = "defnp", visibility = "private" },
      { token = "defmacrop", visibility = "private" },
      { token = "defguardp", visibility = "private" },
    },
  },

  test_markers = {
    files = { "test/**/*_test.exs", "**/test/**/*_test.exs" },
    calls = { "describe", "test" },
  },

  entrypoints = { files = { "mix.exs", "lib/**/application.ex" } },

  string_literals = {
    { kind = "env_var", calls = { "System.get_env", "System.fetch_env", "System.fetch_env!" } },
  },
}
