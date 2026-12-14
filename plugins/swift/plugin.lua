-- The official Swift plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
-- queries/tags.scm is rewritten from the grammar's, whose member patterns tag
-- the enclosing type.
--
-- `import` names a module, not a file: a module is a SwiftPM target, and its
-- files see each other without importing. So imports carry no resolvers, and
-- cross-file names resolve by the workspace's unique definitions.
return {
  name = "swift",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Swift (XCTest, Swift Testing, Vapor)",

  languages = {
    { id = "swift", extensions = { ".swift" }, shebangs = { "swift" } },
  },

  grammar = { official = "swift" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  extraction = {
    keywords = {
      { token = "public", visibility = "public" },
      { token = "open", visibility = "public" },
      { token = "package", visibility = "public" }, -- to the targets of its package
      { token = "internal", visibility = "internal" },
      { token = "fileprivate", visibility = "private" },
      { token = "private", visibility = "private" },
      { token = "static", modifiers = { "static" } },
      { token = "final", modifiers = { "final" } },
      { token = "override", modifiers = { "override" } },
    },
  },

  scopes = {
    scopes = {
      "source_file", "class_body", "enum_class_body", "protocol_body", "function_declaration",
      "init_declaration", "deinit_declaration", "subscript_declaration", "function_body",
      "lambda_literal", "computed_property", "for_statement", "if_statement",
      "while_statement", "repeat_while_statement", "do_statement", "catch_block",
      "switch_entry",
    },
    definitions = {
      { node = "class_declaration", kind = "class" },
      { node = "protocol_declaration", kind = "interface" },
      { node = "function_declaration", kind = "function" },
      { node = "protocol_function_declaration", kind = "method" },
      { node = "init_declaration", kind = "method" },
      { node = "typealias_declaration", kind = "type_alias" },
      { node = "enum_entry", kind = "enum_member" },
      { node = "property_declaration", kind = "variable" },
      { node = "parameter", kind = "variable" },
      { node = "lambda_parameter", kind = "variable" },
    },
    references = { "simple_identifier", "type_identifier" },
  },

  imports = { nodes = { "import_declaration" } },

  -- `let c = Circle(radius: 2)` constructs: Swift has no `new`.
  receivers = { constructions = { "type_call" }, implicit_self = true, unseen_names = "candidates" },

  -- XCTest (test* methods), Swift Testing (@Test).
  test_markers = {
    files = { "Tests/**/*.swift", "**/*Tests.swift" },
    function_prefixes = { "test" },
    annotations = { "Test" },
  },

  -- `@main` types run their static `main`.
  entrypoints = {
    files = { "main.swift", "Sources/*/main.swift" },
    functions = { "main" },
  },

  frameworks = {
    -- app.get("health") { req in ... }: the handler is the trailing closure.
    -- Only a one-segment path is a route string; `app.get("users", ":id")`
    -- spells the path in pieces and is left out.
    {
      name = "vapor",
      detect = { "Package.swift" },
      routes = {
        { calls = { "app.get", "routes.get", "router.get" }, method = "GET" },
        { calls = { "app.post", "routes.post", "router.post" }, method = "POST" },
        { calls = { "app.put", "routes.put", "router.put" }, method = "PUT" },
        { calls = { "app.patch", "routes.patch", "router.patch" }, method = "PATCH" },
        { calls = { "app.delete", "routes.delete", "router.delete" }, method = "DELETE" },
      },
    },
  },

  completion = {
    keywords = {
      "actor", "any", "as", "associatedtype", "async", "await", "break", "case", "catch",
      "class", "continue", "default", "defer", "deinit", "do", "else", "enum", "extension",
      "fallthrough", "false", "fileprivate", "final", "for", "func", "guard", "if", "import",
      "in", "indirect", "init", "inout", "internal", "is", "lazy", "let", "mutating", "nil",
      "nonisolated", "open", "operator", "override", "private", "protocol", "public",
      "repeat", "required", "rethrows", "return", "self", "some", "static", "struct",
      "subscript", "super", "switch", "throw", "throws", "true", "try", "typealias",
      "unowned", "var", "weak", "where", "while",
    },
    snippets = {
      { label = "func", body = "func ${1:name}(${2}) {\n\t$0\n}" },
      { label = "guard", body = "guard let ${1:value} else {\n\treturn$0\n}" },
      { label = "struct", body = "struct ${1:Name} {\n\t$0\n}" },
      { label = "test", body = "func test${1:Name}() {\n\t$0\n}" },
    },
  },

  string_literals = {
    {
      kind = "env_var",
      calls = { "ProcessInfo.processInfo.environment", "getenv", "Environment.get" },
    },
  },
}
