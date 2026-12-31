-- The official TSX plugin (.tsx): plugins/typescript on the TSX grammar, one
-- plugin per grammar. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
-- plugins/typescript and plugins/javascript share most of this file: change
-- the three together.
--
-- Import resolution is native (analysis/src/resolve: relative specs,
-- tsconfig paths/baseUrl, package.json exports, workspaces), so `imports`
-- declares the import forms only.
return {
  name = "tsx",
  version = "0.1.0",
  engine = ">=1.0",
  description = "TypeScript 5 with JSX (React, Next.js)",

  languages = {
    {
      id = "tsx",
      extensions = { ".tsx" },
      -- JavaScript with the types of Flow (React): most of what it writes is TypeScript too, and
      -- the JavaScript grammar loses half the functions of such a file. Each is a syntax error in
      -- a file without types.
      shared_extensions = { ".js", ".jsx", ".mjs" },
      content_markers = {
        "import type {", "import type * from", "import typeof", "export type * =",
        "export type {", "type * = {", "opaque type * =", "function * ( * :", "function * ( ) :",
        "function * ( ... ) :",
      },
    },
  },

  grammar = { official = "tsx" },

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

  -- What TypeScript merges, where files share a scope: scripts, and `declare global`.
  reopened = { kinds = { "interface", "module", "enum" }, package_files = { "package.json" } },

  extraction = {
    keywords = {
      { token = "async", modifiers = { "async" } },
      { token = "get", modifiers = { "getter" } },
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

  entrypoints = {
    files = {
      "src/index.tsx", "src/main.tsx", "src/App.tsx",
      -- Next.js file routes
      "pages/**/*.tsx", "app/**/page.tsx", "app/**/layout.tsx", "app/**/loading.tsx",
      "app/**/error.tsx", "app/**/not-found.tsx", "src/app/**/page.tsx", "src/app/**/layout.tsx",
      -- The JavaScript with types: as plugins/javascript
      "index.js", "main.js", "server.js", "app.js", "bin/**/*.js", "src/index.js", "src/main.js",
      "pages/**/*.js", "pages/**/*.jsx", "app/**/page.js", "app/**/page.jsx", "app/**/route.js",
      "app/**/layout.js", "app/**/layout.jsx", "middleware.js",
    },
    functions = { "main" },
    named = { files = { "**/examples/*.js" } },
  },

  tests = {
    files = {
      "*.test.tsx", "*.spec.tsx", "*.cy.tsx", "*-test.tsx", "*_test.tsx", "**/test/**/test-*.tsx",
      "**/__tests__/**/*.tsx",
      -- The JavaScript with types: as plugins/javascript
      "*.test.js", "*.spec.js", "*.cy.js", "*-test.js", "*_test.js", "**/test/**/test-*.js",
      "**/__tests__/**/*.js", "*.test.jsx", "*.spec.jsx", "*.cy.jsx", "*-test.jsx", "*_test.jsx",
      "**/test/**/test-*.jsx", "**/__tests__/**/*.jsx", "*.test.mjs", "*.spec.mjs", "*.cy.mjs",
      "*-test.mjs", "*_test.mjs", "**/test/**/test-*.mjs", "**/__tests__/**/*.mjs",
    },
    given = {
      {
        files = {
          "**/test/*.js", "**/test/*.mjs", "**/__mocks__/**", "jest.setup.js", "vitest.setup.js",
          "setupTests.js",
        },
        to = "all",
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
      -- The members of its argument, each the same declaration.
      { types = { "Readonly", "Partial", "Required", "NonNullable", "Pick", "Omit" }, through = true },
    },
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
      { node = "readonly_type", role = "annotation", form = "wrapper" }, -- `readonly Row[]`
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
        modifier = "static",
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
      -- `for (const item of items)`: an element of them; `for (const key in items)`: no. Without
      -- a `const`, the name is one there is.
      { node = "for_in_statement", role = "declares", name = "left", object = "right", field = "operator", operators = { "of" }, modifier = "kind", body = "body" },
      { node = "catch_clause", role = "declares", name = "parameter" },
    },
  },
}
