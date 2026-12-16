-- An example of a plugin a third party can drop into its own project and load
-- with plugin::load_plugin_dir / `ulsp` plugin loading. It is not one of the
-- official plugins: it claims its own language id and file extension, so it
-- loads beside every plugin under plugins/ without a collision.
--
-- Everything lives in this one file, including the query text, so a consumer
-- can copy this directory as a starting point and extend it. The grammar is an
-- official one (the Lua grammar), which keeps the example free of a compiled
-- grammar library. The invented `example` language uses Lua-shaped syntax.
--
-- Schema: docs/plugins/schema.md. Walkthrough: docs/plugins/authoring.md.
return {
  name = "example_plugin",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Third-party example plugin: queries, tiers and fixtures in one directory",

  languages = {
    {
      id = "example",
      extensions = { ".example" },
      filenames = { "Examplefile" },
      shebangs = { "example" },
    },
  },

  grammar = { official = "lua" },

  -- Queries inline: a real plugin can point at queries/*.scm instead.
  -- tags and highlights are required for a T1+tags plugin; facts and outline
  -- feed FileFacts and the document outline.
  queries = {
    tags = [[
(function_declaration name: (identifier) @name) @definition.function
(function_call name: (identifier) @name) @reference.call
    ]],
    facts = [[
(function_declaration name: (identifier) @name) @definition.function
(function_call name: (identifier) @name) @reference.call
(function_call
  name: (identifier) @_r (#any-of? @_r "load" "require")
  arguments: (arguments . (string content: (string_content) @import.source))) @import
((function_declaration name: (identifier) @name) @test (#match? @name "^test_"))
    ]],
    highlights = [[
(identifier) @variable
(function_declaration name: (identifier) @function)
(function_declaration) @keyword
(function_call name: (identifier) @function)
(comment) @comment
(string) @string
(number) @number
    ]],
    outline = [[
(function_declaration name: (identifier) @name) @item
    ]],
  },

  extraction = {
    keywords = { { token = "local", visibility = "private" } },
  },

  -- Tier 2: lexical scope, imports and receiver shapes. The tables are
  -- compiled to native rules; Lua is not consulted per node.
  scopes = {
    scopes = { "chunk", "do_statement", "function_declaration", "function_definition" },
    definitions = {
      { node = "function_declaration", kind = "function" },
      { node = "variable_declaration", kind = "variable" },
      { node = "for_numeric_clause", kind = "variable" },
    },
    references = { "identifier" },
  },

  imports = {
    calls = { "load", "require" },
    resolvers = {
      { kind = "module", separator = ".", roots = { "", "src/" }, suffixes = { ".example" } },
      { kind = "relative", separator = ".", suffixes = { ".example" } },
    },
  },

  receivers = {
    member_access = { "colon" },
    constructions = { "new_method" },
    unseen_names = "candidates",
  },

  test_markers = {
    files = { "test/**/*.example", "tests/**/*.example", "**/*_spec.example" },
    calls = { "it", "test", "describe" },
    function_prefixes = { "test_" },
  },

  entrypoints = {
    files = { "main.example", "bin/*.example" },
    functions = { "main" },
  },

  frameworks = {
    {
      name = "example_routes",
      routes = {
        { calls = { "route.get" }, method = "GET" },
        { calls = { "route.post" }, method = "POST" },
      },
    },
  },

  completion = {
    keywords = { "and", "end", "false", "for", "function", "if", "local", "nil", "return", "true" },
  },

  string_literals = {
    { kind = "env_var", calls = { "os.getenv" } },
  },

  -- Tier 3: one row per node type. A construct with no row is unknown, never
  -- guessed. `style` is required; the rest is per-language semantic detail.
  types = {
    style = "typescript",
    nullish = { "nil" },
    opaque = { "any" },
    nodes = {
      { node = "number", role = "literal", type = "number" },
      { node = "string", role = "literal", type = "string" },
      { node = "true", role = "literal", type = "boolean" },
      { node = "false", role = "literal", type = "boolean" },
      { node = "nil", role = "literal", type = "nil" },
      { node = "identifier", role = "identifier" },
      {
        node = "variable_declaration",
        role = "binding",
        names = "variable_list",
        values = "expression_list",
        assign = true,
        local_under = "local_declaration",
      },
      {
        node = "assignment_statement",
        role = "binding",
        names = "variable_list",
        values = "expression_list",
        assign = true,
      },
      { node = "function_declaration", role = "function", name = "name", parameters = "parameters", body = "body" },
      { node = "function_definition", role = "function", parameters = "parameters", body = "body" },
      { node = "dot_index_expression", role = "member", object = "table", property = "field" },
      { node = "method_index_expression", role = "member", object = "table", property = "method", method = true },
      { node = "function_call", role = "call", callee = "name", arguments = "arguments" },
      { node = "table_constructor", role = "table", field = "field", key = "name", value = "value" },
    },
  },
}
