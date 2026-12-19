-- The official TypeScript plugin (.ts, .mts, .cts). Reference:
-- plugins/lua/plugin.lua, docs/plugins/authoring.md; every key:
-- docs/plugins/schema.md. plugins/tsx is this plugin on the TSX grammar, and
-- plugins/javascript shares the ECMAScript part: change the three together.
--
-- Import resolution is native (analysis/src/resolve: relative specs,
-- tsconfig paths/baseUrl, package.json exports, workspaces), so `imports`
-- declares the import forms only.
return {
  name = "typescript",
  version = "0.1.0",
  engine = ">=0.0",
  description = "TypeScript 5",

  languages = {
    {
      id = "typescript",
      extensions = { ".ts", ".mts", ".cts" },
      shebangs = { "ts-node", "deno", "tsx" },
      aliases = { "ts" },
    },
  },

  grammar = { official = "typescript" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
    injections = "queries/injections.scm",
  },

  receivers = { unseen_names = "es_module" },

  extraction = {
    keywords = {
      { token = "async", modifiers = { "async" } },
      { token = "static", modifiers = { "static" } },
      { token = "export", modifiers = { "export" } },
      { token = "const", modifiers = { "const" } },
      { token = "public", visibility = "public" },
      { token = "protected", visibility = "protected" },
      { token = "private", visibility = "private" },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "readonly", modifiers = { "readonly" } },
      { token = "override", modifiers = { "override" } },
    },
    -- `export const LIMIT = 1`: the declarator is the definition.
    wrappers = { "export_statement", "lexical_declaration", "variable_declaration" },
  },

  scopes = {
    scopes = {
      "program", "statement_block", "function_expression", "arrow_function",
      "function_declaration", "method_definition", "class_body", "for_statement",
      "for_in_statement", "catch_clause", "internal_module",
    },
    definitions = {
      { node = "function_declaration", kind = "function" },
      { node = "generator_function_declaration", kind = "function" },
      { node = "class_declaration", kind = "class" },
      { node = "abstract_class_declaration", kind = "class" },
      { node = "interface_declaration", kind = "interface" },
      { node = "type_alias_declaration", kind = "type_alias" },
      { node = "enum_declaration", kind = "enum" },
      { node = "method_definition", kind = "method" },
      { node = "public_field_definition", kind = "field" },
      { node = "internal_module", kind = "namespace" },
    },
    references = { "identifier", "type_identifier", "property_identifier" },
  },

  imports = { calls = { "require", "import" }, nodes = { "import_statement", "export_statement" } },

  -- Jest, Vitest, Mocha, node:test, Playwright, Deno.test.
  test_markers = {
    files = {
      "**/*.test.ts", "**/*.spec.ts", "**/*.test.mts", "**/*.spec.mts", "**/__tests__/**",
      "test/**/*.ts", "tests/**/*.ts", "e2e/**/*.ts",
    },
    calls = { "describe", "suite", "context", "it", "test", "specify", "Deno.test" },
  },

  entrypoints = {
    files = {
      "index.ts", "main.ts", "server.ts", "app.ts", "bin/**", "src/index.ts", "src/main.ts",
      -- Next.js route handlers and middleware; NestJS bootstrap
      "app/**/route.ts", "middleware.ts", "src/main.ts", "pages/api/**/*.ts",
    },
    functions = { "main", "handler", "bootstrap" },
  },

  frameworks = {
    {
      name = "express",
      detect = { "package.json" },
      routes = {
        { calls = { "app.get", "router.get" }, method = "GET" },
        { calls = { "app.post", "router.post" }, method = "POST" },
        { calls = { "app.put", "router.put" }, method = "PUT" },
        { calls = { "app.patch", "router.patch" }, method = "PATCH" },
        { calls = { "app.delete", "router.delete" }, method = "DELETE" },
        { calls = { "app.all", "router.all", "app.use", "router.use" } },
      },
    },
    -- Decorators: @Controller("users") on the class, @Get(":id") on the
    -- handler method. The handler is the decorated method, not an argument:
    -- a consumer finds no handler argument and leaves it unknown.
    {
      name = "nestjs",
      detect = { "nest-cli.json" },
      routes = {
        { calls = { "Get" }, method = "GET" },
        { calls = { "Post" }, method = "POST" },
        { calls = { "Put" }, method = "PUT" },
        { calls = { "Patch" }, method = "PATCH" },
        { calls = { "Delete" }, method = "DELETE" },
        { calls = { "All", "Controller" } },
      },
    },
  },

  completion = {
    keywords = {
      "abstract", "any", "as", "async", "await", "boolean", "break", "case", "catch", "class",
      "const", "continue", "declare", "default", "delete", "do", "else", "enum", "export",
      "extends", "false", "finally", "for", "from", "function", "if", "implements", "import",
      "in", "infer", "instanceof", "interface", "is", "keyof", "let", "namespace", "never", "new",
      "null", "number", "object", "of", "override", "private", "protected", "public", "readonly",
      "return", "satisfies", "static", "string", "super", "switch", "this", "throw", "true",
      "try", "type", "typeof", "undefined", "unknown", "var", "void", "while", "yield",
    },
    snippets = {
      { label = "interface", body = "interface ${1:Name} {\n\t$0\n}" },
      { label = "type", body = "type ${1:Name} = $0;" },
      { label = "function", body = "function ${1:name}(${2}): ${3:void} {\n\t$0\n}" },
      { label = "describe", body = "describe(\"${1:subject}\", () => {\n\t$0\n});" },
      { label = "it", body = "it(\"${1:does something}\", () => {\n\t$0\n});" },
    },
  },

  string_literals = {
    -- `process.env.X` / `process.env["X"]` are member reads, matched in facts.scm.
    { kind = "env_var", calls = { "Deno.env.get" } },
    { kind = "sql_table", calls = { "knex", "supabase.from" } },
  },

  -- Tier 3 (docs/plugins/authoring.md): annotations, inference for locals
  -- and returns, generics, classes, interfaces and object type aliases as
  -- nominal types with members. Classes are closed (a member none declares
  -- is a diagnostic) and calls pass what a function declares.
  types = {
    style = "typescript",
    nullish = { "undefined", "null" },
    opaque = { "any", "unknown", "never", "object" },
    array_type = "Array",
    promise_type = "Promise",
    closed_classes = true,
    static_receivers = true,
    strict_arity = true,
    object_members = {
      "constructor", "toString", "toLocaleString", "valueOf", "hasOwnProperty", "isPrototypeOf",
      "propertyIsEnumerable",
    },
    nodes = {
      { node = "number", role = "literal", type = "number" },
      { node = "string", role = "literal", type = "string" },
      { node = "template_string", role = "literal", type = "string" },
      { node = "true", role = "literal", type = "boolean" },
      { node = "false", role = "literal", type = "boolean" },
      { node = "null", role = "literal", type = "null" },
      { node = "undefined", role = "literal", type = "undefined" },

      { node = "type_annotation", role = "annotation", form = "wrapper" },
      { node = "parenthesized_type", role = "annotation", form = "wrapper" },
      { node = "predefined_type", role = "annotation", form = "primitive" },
      { node = "type_identifier", role = "annotation", form = "named" },
      { node = "nested_type_identifier", role = "annotation", form = "named" },
      { node = "generic_type", role = "annotation", form = "generic", name = "name", arguments = "type_arguments" },
      { node = "array_type", role = "annotation", form = "array" },
      { node = "union_type", role = "annotation", form = "union" },
      { node = "literal_type", role = "annotation", form = "literal" },

      { node = "variable_declarator", role = "binding", name = "name", annotation = "type", value = "value" },
      { node = "assignment_expression", role = "binding", name = "left", value = "right", assign = true },
      { node = "required_parameter", role = "parameter", name = "pattern", annotation = "type", value = "value" },
      {
        node = "optional_parameter",
        role = "parameter",
        name = "pattern",
        annotation = "type",
        value = "value",
        optional = true,
      },

      -- Functions, methods and signatures (an overload's signature too).
      {
        node = "function_declaration",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        body = "body",
        type_parameters = "type_parameters",
      },
      {
        node = "generator_function_declaration",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        body = "body",
        type_parameters = "type_parameters",
      },
      {
        node = "function_signature",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        type_parameters = "type_parameters",
      },
      {
        node = "function_expression",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        body = "body",
        type_parameters = "type_parameters",
      },
      {
        node = "arrow_function",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        body = "body",
        type_parameters = "type_parameters",
      },
      {
        node = "method_definition",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        body = "body",
        type_parameters = "type_parameters",
        modifier = "static",
      },
      {
        node = "method_signature",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        type_parameters = "type_parameters",
      },
      {
        node = "abstract_method_signature",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        type_parameters = "type_parameters",
      },

      -- Classes, interfaces, object type aliases (`type A = B` with B a type
      -- the annotation rows read is an alias of B).
      {
        node = "class_declaration",
        role = "class",
        name = "name",
        body = "body",
        type_parameters = "type_parameters",
        extends = "extends_clause",
      },
      {
        node = "abstract_class_declaration",
        role = "class",
        name = "name",
        body = "body",
        type_parameters = "type_parameters",
        extends = "extends_clause",
      },
      {
        node = "interface_declaration",
        role = "class",
        name = "name",
        body = "body",
        type_parameters = "type_parameters",
        extends = "extends_type_clause",
      },
      { node = "type_alias_declaration", role = "class", name = "name", body = "value", type_parameters = "type_parameters" },
      {
        node = "public_field_definition",
        role = "field",
        name = "name",
        annotation = "type",
        value = "value",
        modifier = "static",
        optional = true,
        operators = { "?" },
      },
      -- `title?: string`: undefined where it is absent.
      { node = "property_signature", role = "field", name = "name", annotation = "type", optional = true, operators = { "?" } },

      {
        node = "member_expression",
        role = "member",
        object = "object",
        property = "property",
        optional = true,
        operators = { "optional_chain" },
      },
      { node = "call_expression", role = "call", callee = "function", arguments = "arguments" },
      {
        node = "new_expression",
        role = "construct",
        callee = "constructor",
        arguments = "arguments",
        type_parameters = "type_arguments",
      },

      {
        node = "binary_expression",
        role = "operator",
        field = "operator",
        operators = { "-", "*", "/", "%", "**", "&", "|", "^", "<<", ">>", ">>>" },
        type = "number",
      },
      {
        node = "binary_expression",
        role = "operator",
        field = "operator",
        operators = { "<", ">", "<=", ">=", "==", "!=", "===", "!==", "instanceof", "in" },
        type = "boolean",
      },
      { node = "unary_expression", role = "operator", field = "operator", operators = { "!" }, type = "boolean" },
      { node = "unary_expression", role = "operator", field = "operator", operators = { "typeof" }, type = "string" },
      { node = "unary_expression", role = "operator", field = "operator", operators = { "-", "+", "~" }, type = "number" },
      { node = "update_expression", role = "operator", field = "operator", operators = { "++", "--" }, type = "number" },

      {
        node = "object",
        role = "record",
        field = "pair",
        key = "key",
        value = "value",
        shorthand = "shorthand_property_identifier",
      },
      { node = "return_statement", role = "return" },
      { node = "parenthesized_expression", role = "transparent" },
      { node = "non_null_expression", role = "transparent", present = "!" },
      { node = "satisfies_expression", role = "transparent" },
      { node = "as_expression", role = "cast" },
      { node = "await_expression", role = "await" },
      { node = "array", role = "array" },
      { node = "subscript_expression", role = "index", object = "object" },
      { node = "identifier", role = "identifier" },
      { node = "this", role = "self" },
      { node = "statement_block", role = "scope" },
      { node = "for_statement", role = "scope" },
      { node = "for_in_statement", role = "declares", name = "left" },
      { node = "catch_clause", role = "declares", name = "parameter" },
    },
  },
}
