-- The official Lua plugin, and the reference every other plugin is written
-- against: docs/plugins/authoring.md walks through it tier by tier.
-- Schema: docs/plugins/schema.md. Check it: `ulsp plugin check plugins/lua`.
return {
  name = "lua",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Lua 5.1-5.4 and LuaJIT",

  languages = {
    {
      id = "lua",
      extensions = { ".lua" },
      filenames = { ".luacheckrc", ".busted" },
      shebangs = { "lua", "luajit" },
    },
  },

  grammar = { official = "lua" },

  -- Tier 1: everything an editor and `explore` need without name resolution.
  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
    injections = "queries/injections.scm",
  },

  -- How definitions read: `local function f` is private to its chunk.
  extraction = {
    keywords = { { token = "local", visibility = "private" } },
  },

  -- Tier 2: lexical scope. Lua scoping is regular, so tables cover it all.
  scopes = {
    scopes = {
      "chunk",
      "do_statement",
      "while_statement",
      "repeat_statement",
      "if_statement",
      "for_statement",
      "function_declaration",
      "function_definition",
    },
    definitions = {
      { node = "function_declaration", kind = "function" },
      { node = "for_numeric_clause", kind = "variable" },
    },
    references = { "identifier" },
  },

  -- require("a.b") -> a/b.lua or a/b/init.lua, from the root, lua/ or src/,
  -- then from the requiring file's own dir.
  imports = {
    calls = { "require" },
    resolvers = {
      {
        kind = "module",
        separator = ".",
        roots = { "", "lua/", "src/" },
        suffixes = { ".lua", "/init.lua" },
      },
      { kind = "relative", separator = ".", suffixes = { ".lua", "/init.lua" } },
    },
  },

  test_markers = {
    files = { "spec/**/*_spec.lua", "**/*_spec.lua", "test/**/*.lua", "tests/**/*.lua" },
    calls = { "describe", "it", "test" },
  },

  entrypoints = {
    files = { "main.lua", "bin/*.lua" },
  },

  frameworks = {
    {
      name = "lapis",
      routes = {
        { calls = { "app:get" }, method = "GET" },
        { calls = { "app:post" }, method = "POST" },
        { calls = { "app:match" } },
      },
    },
  },

  completion = {
    keywords = {
      "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto",
      "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true",
      "until", "while",
    },
    snippets = {
      { label = "function", body = "function ${1:name}(${2})\n\t$0\nend" },
      { label = "local function", body = "local function ${1:name}(${2})\n\t$0\nend" },
      { label = "for pairs", body = "for ${1:k}, ${2:v} in pairs(${3:t}) do\n\t$0\nend" },
      { label = "for ipairs", body = "for ${1:i}, ${2:v} in ipairs(${3:t}) do\n\t$0\nend" },
      { label = "if", body = "if ${1:cond} then\n\t$0\nend" },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "os.getenv" } },
  },
}
