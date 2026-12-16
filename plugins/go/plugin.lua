-- The official Go plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- Import resolution is native (analysis/src/resolve: the module path from
-- go.mod, a package is its directory), so `imports` declares the import form
-- only: every Go import is a string path in `import_spec`, optionally with an
-- alias, `.` or `_` name. The `@import` capture in facts.scm is the extractor.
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

  -- `import_spec` is the node holding the string path. It covers plain,
  -- aliased, dot and blank imports; facts.scm's @import captures read its
  -- optional name and path. Import resolution itself is native.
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

  -- Route discovery is not tied to one alias or one framework. The rules
  -- name conventional callees of net/http, Gin/Echo and Chi; an unrecognised
  -- call is left alone, never guessed to be a route. Each route string is in
  -- one framework only, so a call is never claimed twice.
  frameworks = {
    -- mux.HandleFunc("/users/{id}", show); Go 1.22 method patterns.
    {
      name = "net/http",
      routes = {
        { calls = { "http.HandleFunc", "mux.HandleFunc", "router.HandleFunc",
                    "r.HandleFunc", "s.HandleFunc", "srv.HandleFunc" } },
        { calls = { "http.Handle", "mux.Handle", "router.Handle", "r.Handle" } },
      },
    },
    -- Gin: r.GET("/users/:id", show), r.Group("/api"), r.Any(...).
    -- Echo: e.GET("/users/:id", show), g.Group(...).
    -- Chi: r.Get("/users/{id}", show), r.Route(...), r.Mount(...).
    {
      name = "gin",
      detect = { "go.mod" },
      routes = {
        { calls = { "r.GET", "router.GET", "g.GET", "api.GET", "e.GET", "eng.GET" }, method = "GET" },
        { calls = { "r.POST", "router.POST", "g.POST", "api.POST", "e.POST", "eng.POST" }, method = "POST" },
        { calls = { "r.PUT", "router.PUT", "g.PUT", "api.PUT", "e.PUT", "eng.PUT" }, method = "PUT" },
        { calls = { "r.PATCH", "router.PATCH", "g.PATCH", "api.PATCH", "e.PATCH", "eng.PATCH" }, method = "PATCH" },
        { calls = { "r.DELETE", "router.DELETE", "g.DELETE", "api.DELETE", "e.DELETE", "eng.DELETE" }, method = "DELETE" },
        { calls = { "r.Any", "router.Any", "g.Any", "e.Any", "eng.Any" } },
        -- `Group` is shared by Gin (`/api`), Echo and Chi's `r.Group`.
        { calls = { "r.Group", "router.Group", "g.Group", "api.Group",
                    "e.Group", "eng.Group" } },
      },
    },
    -- Chi uses title-case HTTP methods and `Route`/`Mount` for subtrees.
    {
      name = "chi",
      detect = { "go.mod" },
      routes = {
        { calls = { "r.Get", "router.Get", "mux.Get", "chi.Get" }, method = "GET" },
        { calls = { "r.Post", "router.Post", "mux.Post", "chi.Post" }, method = "POST" },
        { calls = { "r.Put", "router.Put", "mux.Put", "chi.Put" }, method = "PUT" },
        { calls = { "r.Patch", "router.Patch", "mux.Patch", "chi.Patch" }, method = "PATCH" },
        { calls = { "r.Delete", "router.Delete", "mux.Delete", "chi.Delete" }, method = "DELETE" },
        -- `Route`/`Mount` are Chi's subtree calls, not Gin's. Wildcard
        -- `Any` and `HandleFunc` are not duplicated here either.
        { calls = { "r.Route", "router.Route", "mux.Route",
                    "r.Mount", "router.Mount", "mux.Mount" } },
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
    style = "typescript",
    opaque = { "any" },
    primitives = {
      "bool", "string", "int", "int8", "int16", "int32", "int64", "uint", "uint8", "uint16", "uint32",
      "uint64", "uintptr", "byte", "rune", "float32", "float64", "complex64", "complex128",
    },
    array_type = "Array",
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
      -- Go methods cannot declare their own type parameters, but naming the
      -- field keeps the function rule identical to a generic function's; a
      -- missing field binds nothing.
      {
        node = "method_declaration",
        role = "function",
        name = "name",
        object = "receiver",
        parameters = "parameters",
        result = "result",
        body = "body",
        type_parameters = "type_parameters",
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
