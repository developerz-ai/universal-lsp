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

  -- Tier 3: declared types of variables, parameters, results and struct
  -- fields; `:=` from a literal, a composite literal, a conversion or a call;
  -- methods through their receiver. A pointer reads as the type it points to
  -- (`*Store` is `Store`: the same methods), and a multi-value result as its
  -- first value (`s, err := New()` types `s`). Maps, channels, embedded
  -- fields, generic receivers and untyped constants are unknown.
  types = {
    style = "go",
    opaque = { "any" },
    primitives = {
      "bool", "string", "int", "int8", "int16", "int32", "int64", "uint", "uint8", "uint16", "uint32",
      "uint64", "uintptr", "byte", "rune", "float32", "float64", "complex64", "complex128",
    },
    array_type = "[]",
    static_receivers = true,
    nodes = {
      { node = "int_literal", role = "literal", type = "int" },
      { node = "float_literal", role = "literal", type = "float64" },
      { node = "interpreted_string_literal", role = "literal", type = "string" },
      { node = "raw_string_literal", role = "literal", type = "string" },
      { node = "rune_literal", role = "literal", type = "rune" },
      { node = "true", role = "literal", type = "bool" },
      { node = "false", role = "literal", type = "bool" },
      { node = "identifier", role = "identifier" },
      -- A type's name: the type in an annotation, the type itself in `Store{}`.
      { node = "type_identifier", role = "identifier" },
      { node = "type_identifier", role = "annotation", form = "named" },
      { node = "pointer_type", role = "annotation", form = "wrapper" },
      { node = "parenthesized_type", role = "annotation", form = "wrapper" },
      { node = "slice_type", role = "annotation", form = "array" },
      { node = "generic_type", role = "annotation", form = "generic", name = "type", arguments = "type_arguments" },
      { node = "type_elem", role = "annotation", form = "wrapper" },
      -- `(Store, error)` as a result: its first value.
      { node = "parameter_list", role = "annotation", form = "wrapper" },
      { node = "parameter_declaration", role = "annotation", form = "wrapper", annotation = "type" },
      { node = "parameter_declaration", role = "parameter", name = "name", annotation = "type" },
      { node = "short_var_declaration", role = "binding", names = "expression_list", values = "expression_list" },
      { node = "var_spec", role = "binding", name = "name", annotation = "type", value = "value" },
      -- An untyped constant takes the type its use needs: unknown.
      { node = "const_spec", role = "declares", names = "identifier" },
      -- The iterable (`value`) is read before the loop's names exist.
      { node = "range_clause", role = "declares", name = "left", value = "right" },
      -- `switch v := x.(type)`: the guard reads the names before it (the
      -- outer ones, an initializer's); `v`, whose type differs per case, has
      -- none and ends with the switch.
      { node = "type_switch_statement", role = "scope", name = "alias", value = "value" },
      { node = "expression_list", role = "transparent" },
      { node = "parenthesized_expression", role = "transparent" },
      { node = "literal_element", role = "transparent" },
      {
        node = "unary_expression",
        role = "transparent",
        field = "operator",
        operators = { "&", "*", "-", "+", "!", "^" },
      },
      {
        node = "function_declaration",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "result",
        body = "body",
        type_parameters = "type_parameters",
      },
      -- `object`: the receiver, whose type the method is a member of.
      {
        node = "method_declaration",
        role = "function",
        name = "name",
        object = "receiver",
        parameters = "parameters",
        result = "result",
        body = "body",
      },
      { node = "method_elem", role = "function", name = "name", parameters = "parameters", result = "result" },
      { node = "func_literal", role = "function", parameters = "parameters", result = "result", body = "body" },
      { node = "block", role = "scope" },
      { node = "if_statement", role = "scope" },
      { node = "for_statement", role = "scope" },
      { node = "expression_switch_statement", role = "scope" },
      { node = "expression_case", role = "scope" },
      { node = "default_case", role = "scope" },
      { node = "type_case", role = "scope" },
      { node = "communication_case", role = "scope" },
      { node = "return_statement", role = "return" },
      -- `field`: a struct's members sit in this list under the body; any
      -- other body (`type Celsius float64`) is a type of its own, no alias.
      {
        node = "type_spec",
        role = "class",
        name = "name",
        body = "type",
        field = "field_declaration_list",
        type_parameters = "type_parameters",
      },
      { node = "type_alias", role = "class", name = "name", body = "type" },
      { node = "field_declaration", role = "field", name = "name", annotation = "type" },
      { node = "selector_expression", role = "member", object = "operand", property = "field" },
      { node = "call_expression", role = "call", callee = "function", arguments = "arguments" },
      { node = "composite_literal", role = "construct", callee = "type", arguments = "body" },
      { node = "literal_value", role = "record", field = "keyed_element", key = "key", value = "value" },
      { node = "type_assertion_expression", role = "cast" },
      { node = "type_conversion_expression", role = "cast", annotation = "type", value = "operand" },
      { node = "index_expression", role = "index", object = "operand" },
      {
        node = "binary_expression",
        role = "operator",
        field = "operator",
        operators = { "==", "!=", "<", "<=", ">", ">=", "&&", "||" },
        type = "bool",
      },
    },
  },
}
