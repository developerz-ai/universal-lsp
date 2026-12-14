-- The official JavaScript plugin (.js, .mjs, .cjs, .jsx). Reference:
-- plugins/lua/plugin.lua, docs/plugins/authoring.md; every key:
-- docs/plugins/schema.md. plugins/typescript and plugins/tsx share most of
-- this file: change the three together.
--
-- Import resolution is native (analysis/src/resolve: relative specs,
-- package.json exports/main, workspaces, tsconfig/jsconfig paths), so
-- `imports` declares the import forms only.
return {
  name = "javascript",
  version = "0.1.0",
  engine = ">=0.0",
  description = "JavaScript (ES2024, CommonJS, JSX)",

  languages = {
    {
      id = "javascript",
      extensions = { ".js", ".mjs", ".cjs", ".jsx" },
      shebangs = { "node", "nodejs" },
      aliases = { "js", "jsx" },
    },
  },

  grammar = { official = "javascript" },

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
    },
    -- `export const LIMIT = 1`: the declarator is the definition.
    wrappers = { "export_statement", "lexical_declaration", "variable_declaration" },
  },

  scopes = {
    scopes = {
      "program", "statement_block", "function_expression", "arrow_function",
      "function_declaration", "method_definition", "class_body", "for_statement",
      "for_in_statement", "catch_clause",
    },
    definitions = {
      { node = "function_declaration", kind = "function" },
      { node = "generator_function_declaration", kind = "function" },
      { node = "class_declaration", kind = "class" },
      { node = "method_definition", kind = "method" },
      { node = "field_definition", name = "property", kind = "field" },
    },
    references = { "identifier", "property_identifier", "shorthand_property_identifier" },
  },

  imports = { calls = { "require", "import" }, nodes = { "import_statement", "export_statement" } },

  -- Jest, Vitest, Mocha, node:test, Playwright.
  test_markers = {
    files = {
      "**/*.test.js", "**/*.spec.js", "**/*.test.mjs", "**/*.spec.mjs", "**/*.test.jsx",
      "**/*.spec.jsx", "**/__tests__/**", "test/**/*.js", "tests/**/*.js", "e2e/**/*.js",
    },
    calls = { "describe", "suite", "context", "it", "test", "specify" },
  },

  entrypoints = {
    files = {
      "index.js", "main.js", "server.js", "app.js", "bin/**", "src/index.js", "src/main.js",
      -- Next.js file routes
      "pages/**/*.js", "pages/**/*.jsx", "app/**/page.js", "app/**/page.jsx", "app/**/route.js",
      "app/**/layout.js", "app/**/layout.jsx", "middleware.js",
    },
    functions = { "main", "handler" },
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
  },

  completion = {
    keywords = {
      "async", "await", "break", "case", "catch", "class", "const", "continue", "debugger",
      "default", "delete", "do", "else", "export", "extends", "false", "finally", "for", "from",
      "function", "if", "import", "in", "instanceof", "let", "new", "null", "of", "return",
      "static", "super", "switch", "this", "throw", "true", "try", "typeof", "undefined", "var",
      "void", "while", "yield",
    },
    snippets = {
      { label = "function", body = "function ${1:name}(${2}) {\n\t$0\n}" },
      { label = "arrow", body = "(${1}) => {\n\t$0\n}" },
      { label = "describe", body = "describe(\"${1:subject}\", () => {\n\t$0\n});" },
      { label = "it", body = "it(\"${1:does something}\", () => {\n\t$0\n});" },
      { label = "import", body = "import { ${2} } from \"${1:module}\";" },
    },
  },

  string_literals = {
    -- `process.env.X` / `process.env["X"]` are member reads, matched in facts.scm.
    { kind = "env_var", calls = { "Deno.env.get" } },
    { kind = "sql_table", calls = { "knex", "supabase.from" } },
  },
}
