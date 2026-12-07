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
    wrappers = { "export_statement" },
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
}
