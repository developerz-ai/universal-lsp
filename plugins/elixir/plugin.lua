-- The official Elixir plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
-- Definitions and references come from queries/tags.scm (upstream
-- tree-sitter-elixir, adapted): Elixir defines everything through calls
-- (defmodule, def, defmacro), matched by callee name.
--
-- `alias`/`import`/`use` name modules, not files: Mix compiles every file of
-- the project, and the module-to-file convention (Shop.UserRepo ->
-- lib/shop/user_repo.ex) is a naming habit, not a rule. So queries/facts.scm
-- records them and they stay unresolved; cross-file names resolve by the workspace's
-- unique definitions.
return {
  name = "elixir",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Elixir (Mix, ExUnit, Phoenix, Ecto)",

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
    locals = "queries/locals.scm",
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

  -- Definitions are calls (`def name(...)`), so `scopes.definitions`, which
  -- reads a node's name field, cannot state them; queries/locals.scm does.
  -- No `receivers`: Elixir has no objects, `Mod.f()` is a path.
  scopes = {
    scopes = { "source", "do_block", "anonymous_function", "stab_clause" },
    references = { "identifier", "alias" },
  },

  test_markers = {
    files = { "test/**/*_test.exs", "**/test/**/*_test.exs" },
    calls = { "describe", "test" },
  },

  entrypoints = { files = { "mix.exs", "lib/**/application.ex" } },

  frameworks = {
    -- lib/*_web/router.ex: get "/users/:id", UserController, :show
    {
      name = "phoenix",
      detect = { "mix.exs" },
      routes = {
        { calls = { "get" }, method = "GET" },
        { calls = { "post" }, method = "POST" },
        { calls = { "put" }, method = "PUT" },
        { calls = { "patch" }, method = "PATCH" },
        { calls = { "delete" }, method = "DELETE" },
        { calls = { "resources", "live", "forward", "options", "head" } },
      },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "System.get_env", "System.fetch_env", "System.fetch_env!" } },
  },
}
