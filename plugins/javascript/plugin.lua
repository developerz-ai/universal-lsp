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
  engine = ">=1.0",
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

  receivers = {
    constructors = { "constructor" },
    unseen_names = "es_module",
    family = "javascript",
    callable_fields = true,
    globals = {
      "Array", "ArrayBuffer", "Atomics", "BigInt", "Boolean", "Buffer", "Bun", "DataView", "Date",
      "Deno", "Error", "Function", "Intl", "JSON", "Map", "Math", "Number", "Object", "Promise",
      "Proxy", "RangeError", "ReadonlyArray", "ReadonlyMap", "ReadonlySet", "Reflect", "RegExp",
      "Set", "String", "Symbol", "TypeError", "URL", "URLSearchParams", "WeakMap", "WeakRef",
      "WeakSet", "console", "crypto", "document", "localStorage", "navigator", "performance",
      "process", "sessionStorage",
    },
  },

  extraction = {
    keywords = {
      { token = "async", modifiers = { "async" } },
      { token = "get", modifiers = { "getter" } },
      { token = "static", modifiers = { "static" } },
      { token = "export", modifiers = { "export" } },
      { token = "const", modifiers = { "const" } },
    },
    -- `export const LIMIT = 1`: the declarator is the definition.
    wrappers = { "export_statement", "lexical_declaration", "variable_declaration" },
  },

  entrypoints = {
    files = {
      "index.js", "main.js", "server.js", "app.js", "bin/**", "src/index.js", "src/main.js",
      -- Next.js file routes
      "pages/**/*.js", "pages/**/*.jsx", "app/**/page.js", "app/**/page.jsx", "app/**/route.js",
      "app/**/layout.js", "app/**/layout.jsx", "middleware.js",
    },
    functions = { "main", "handler" },
    named = { files = { "**/examples/*.js" } },
  },

  tests = {
    files = {
      "*.test.js", "*.spec.js", "*.cy.js", "*-test.js", "*_test.js", "**/test/**/test-*.js",
      "**/__tests__/**/*.js", "*.test.jsx", "*.spec.jsx", "*.cy.jsx", "*-test.jsx", "*_test.jsx",
      "**/test/**/test-*.jsx", "**/__tests__/**/*.jsx", "*.test.mjs", "*.spec.mjs", "*.cy.mjs",
      "*-test.mjs", "*_test.mjs", "**/test/**/test-*.mjs", "**/__tests__/**/*.mjs", "*.test.cjs",
      "*.spec.cjs", "*.cy.cjs", "*-test.cjs", "*_test.cjs", "**/test/**/test-*.cjs",
      "**/__tests__/**/*.cjs",
    },
    given = {
      {
        files = {
          -- Mocha loads each file of `test/` into one process, with the hooks at its top.
          "**/test/*.js", "**/test/*.mjs", "**/test/*.cjs",
          "**/__mocks__/**", "jest.setup.js", "vitest.setup.js", "setupTests.js",
        },
        to = "all",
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

  -- Tier 3: TypeScript's rules without its annotations (plugins/typescript): what a value
  -- is comes from how it is made. Classes are open, since any code can add a member, and a
  -- call may pass fewer or more arguments than a function names.
  types = {
    style = "typescript",
    nullish = { "undefined", "null" },
    array_type = "Array",
    promise_type = "Promise",
    -- What the standard library's types hand on. Not `find()` and `filter()`: a function
    -- `(r): r is Sub` given to one makes it a list of another type.
    wrappers = {
      { types = { "Promise", "PromiseLike" }, gives = { "await" }, keeps = { "catch()", "finally()" }, passes = { "then" } },
      {
        types = { "Array", "ReadonlyArray" },
        gives = { "[]", "for", "at()", "pop()", "shift()" },
        keeps = { "slice()", "concat()", "reverse()", "sort()", "toSorted()", "toReversed()", "splice()" },
        makes = { { type = "Iterable", by = { "values()" } } },
        passes = {
          "forEach", "map", "filter", "find", "findIndex", "findLast", "findLastIndex", "some", "every",
          "flatMap", "sort", "toSorted",
        },
      },
      {
        types = { "Set", "ReadonlySet" },
        gives = { "for" },
        makes = { { type = "Iterable", by = { "values()", "keys()" } } },
        passes = { "forEach" },
      },
      {
        types = { "Map", "ReadonlyMap", "WeakMap" },
        argument = 2,
        gives = { "get()" },
        makes = { { type = "Iterable", by = { "values()" } } },
        passes = { "forEach" },
      },
      {
        types = {
          "Iterable", "Iterator", "IterableIterator", "MapIterator", "SetIterator", "ArrayIterator",
          "Generator", "AsyncIterable", "AsyncGenerator", "AsyncIterableIterator",
        },
        gives = { "for" },
      },
      { types = { "WeakRef" }, gives = { "deref()" } },
    },
    static_receivers = true,
    doc_types = true, -- `/** @param {Repo} repo */`
    nodes = {
      { node = "number", role = "literal", type = "number" },
      { node = "string", role = "literal", type = "string" },
      { node = "template_string", role = "literal", type = "string" },
      { node = "true", role = "literal", type = "boolean" },
      { node = "false", role = "literal", type = "boolean" },
      { node = "null", role = "literal", type = "null" },
      { node = "undefined", role = "literal", type = "undefined" },

      { node = "variable_declarator", role = "binding", name = "name", value = "value" },
      { node = "assignment_expression", role = "binding", name = "left", value = "right", assign = true },
      -- `(size = 1) =>`: a parameter that is a bare name has no node of its own.
      { node = "assignment_pattern", role = "parameter", name = "left", value = "right" },

      { node = "function_declaration", role = "function", name = "name", parameters = "parameters", body = "body" },
      { node = "generator_function_declaration", role = "function", name = "name", parameters = "parameters", body = "body" },
      { node = "function_expression", role = "function", name = "name", parameters = "parameters", body = "body" },
      { node = "arrow_function", role = "function", name = "name", parameters = "parameters", body = "body" },
      {
        node = "method_definition",
        role = "function",
        name = "name",
        parameters = "parameters",
        body = "body",
        modifier = "static",
      },
      { node = "class_declaration", role = "class", name = "name", body = "body", extends = "class_heritage" },
      { node = "field_definition", role = "field", name = "property", value = "value", modifier = "static" },

      {
        node = "member_expression",
        role = "member",
        object = "object",
        property = "property",
        optional = true,
        operators = { "optional_chain" },
      },
      { node = "call_expression", role = "call", callee = "function", arguments = "arguments" },
      { node = "new_expression", role = "construct", callee = "constructor", arguments = "arguments" },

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
      { node = "await_expression", role = "await" },
      { node = "array", role = "array" },
      { node = "subscript_expression", role = "index", object = "object" },
      { node = "identifier", role = "identifier" },
      { node = "this", role = "self" },
      { node = "statement_block", role = "scope" },
      { node = "for_statement", role = "scope" },
      -- `for (const item of items)`: an element of them; `for (const key in items)`: no. Without
      -- a `const`, the name is one there is.
      { node = "for_in_statement", role = "declares", name = "left", object = "right", field = "operator", operators = { "of" }, modifier = "kind", body = "body" },
      -- `api ||= other`, `n += 1`: what holds it from then on is not told.
      { node = "augmented_assignment_expression", role = "declares", name = "left", value = "right", assign = true },
      { node = "catch_clause", role = "declares", name = "parameter" },
    },
  },
}
