-- The official Go plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- Import resolution is native (analysis/src/resolve: the module path from
-- go.mod, a package is its directory), so `imports` declares the import
-- form only.
return {
  name = "go",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Go 1.22 (net/http, Gin, Echo, Chi)",

  languages = {
    { id = "go", extensions = { ".go" }, aliases = { "golang" } },
  },

  grammar = { official = "go" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  extraction = { name_visibility = "capitalized_is_public" },

  scopes = {
    scopes = {
      "source_file", "function_declaration", "method_declaration", "func_literal", "block",
      "for_statement", "if_statement", "expression_switch_statement", "type_switch_statement",
    },
    definitions = {
      { node = "function_declaration", kind = "function" },
      { node = "method_declaration", kind = "method" },
      { node = "type_alias", kind = "type_alias" },
      { node = "const_spec", kind = "constant" },
      { node = "field_declaration", kind = "field" },
    },
    references = { "identifier", "type_identifier", "field_identifier", "package_identifier" },
  },

  imports = { nodes = { "import_spec" } },

  receivers = {
    constructions = { "literal", "any_case_literal" },
    declarations = "name_type",
    directory_package = true,
    unseen_names = "module",
  },

  test_markers = {
    files = { "**/*_test.go" },
    function_prefixes = { "Test", "Benchmark", "Fuzz", "Example" },
  },

  entrypoints = {
    files = { "main.go", "cmd/**/main.go" },
    functions = { "main", "init" },
  },

  frameworks = {
    -- mux.HandleFunc("/users/{id}", show)
    { name = "net/http", routes = { { calls = { "http.HandleFunc", "http.Handle", "mux.HandleFunc", "mux.Handle" } } } },
    -- r.GET("/users/:id", show)
    {
      name = "gin",
      detect = { "go.mod" },
      routes = {
        { calls = { "r.GET", "router.GET", "g.GET", "api.GET" }, method = "GET" },
        { calls = { "r.POST", "router.POST", "g.POST", "api.POST" }, method = "POST" },
        { calls = { "r.PUT", "router.PUT", "g.PUT", "api.PUT" }, method = "PUT" },
        { calls = { "r.PATCH", "router.PATCH", "g.PATCH", "api.PATCH" }, method = "PATCH" },
        { calls = { "r.DELETE", "router.DELETE", "g.DELETE", "api.DELETE" }, method = "DELETE" },
        { calls = { "r.Any", "router.Any", "r.Group", "router.Group" } },
      },
    },
  },

  completion = {
    keywords = {
      "break", "case", "chan", "const", "continue", "default", "defer", "else", "fallthrough",
      "for", "func", "go", "goto", "if", "import", "interface", "map", "package", "range",
      "return", "select", "struct", "switch", "type", "var", "nil", "true", "false", "iota",
    },
    snippets = {
      { label = "func", body = "func ${1:name}(${2}) ${3:error} {\n\t$0\n}" },
      { label = "iferr", body = "if err != nil {\n\treturn ${1:err}\n}" },
      { label = "test", body = "func Test${1:Name}(t *testing.T) {\n\t$0\n}" },
      { label = "main", body = "package main\n\nfunc main() {\n\t$0\n}" },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "os.Getenv", "os.LookupEnv" } },
  },
}
