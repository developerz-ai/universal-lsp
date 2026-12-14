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

  receivers = { unseen_names = "candidates" },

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

  completion = {
    keywords = {
      "after", "alias", "and", "case", "catch", "cond", "def", "defdelegate", "defexception",
      "defguard", "defguardp", "defimpl", "defmacro", "defmacrop", "defmodule", "defoverridable",
      "defp", "defprotocol", "defstruct", "do", "else", "end", "false", "fn", "for", "if",
      "import", "in", "nil", "not", "or", "quote", "raise", "receive", "require", "rescue",
      "reraise", "super", "throw", "true", "try", "unless", "unquote", "unquote_splicing", "use",
      "when", "with",
    },
    snippets = {
      { label = "defmodule", body = "defmodule ${1:Name} do\n\t$0\nend" },
      { label = "def", body = "def ${1:name}(${2}) do\n\t$0\nend" },
      { label = "defp", body = "defp ${1:name}(${2}) do\n\t$0\nend" },
      { label = "case", body = "case ${1:value} do\n\t${2:pattern} -> $0\nend" },
      { label = "test", body = "test \"${1:does something}\" do\n\t$0\nend" },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "System.get_env", "System.fetch_env", "System.fetch_env!" } },
    -- Ecto: schema "users" do.
    { kind = "sql_table", calls = { "schema" } },
  },
}
