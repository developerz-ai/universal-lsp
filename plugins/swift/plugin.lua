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
      { token = "package", visibility = "package" }, -- to the targets of its package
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

  -- Tier 3. Declared types, a constant's or variable's from its value, `Store()`,
  -- members with and without `self`, static members through the type, members
  -- an extension adds (in another file too), optionals: `?.`, `!`, `??`, `as?`,
  -- `if let`, `guard let`. Unknown: literals (their type follows their use),
  -- what a pattern binds, `try?`, a closure's result unless declared, tuples,
  -- dictionary literals, `some`/`any` types, and what a protocol's extension gives.
  types = {
    style = "swift",
    nullish = { "nil" },
    array_type = "Array",
    open_classes = true,
    static_receivers = true,
    bare_members = true,
    -- Values a method changes in place: `self.lines.append(l)` writes `lines`.
    -- Only names no non-mutating overload of the standard library or
    -- Foundation shares (`String.write(to:)` is not, so `write` is left out).
    mutating = {
      {
        type = "Array",
        methods = {
          "append", "insert", "remove", "removeFirst", "removeLast", "removeAll",
          "removeSubrange", "replaceSubrange", "popLast", "reserveCapacity", "sort",
          "reverse", "shuffle", "swapAt", "partition",
        },
      },
      {
        type = "Set",
        methods = {
          "insert", "remove", "removeFirst", "removeAll", "update", "popFirst",
          "formUnion", "formIntersection", "formSymmetricDifference", "subtract",
          "reserveCapacity",
        },
      },
      {
        type = "Dictionary",
        methods = {
          "updateValue", "removeValue", "removeAll", "merge", "remove", "popFirst",
          "reserveCapacity",
        },
      },
      {
        type = "String",
        methods = {
          "append", "insert", "remove", "removeFirst", "removeLast", "removeAll",
          "removeSubrange", "replaceSubrange", "popLast", "reserveCapacity",
        },
      },
    },
    nodes = {
      { node = "nil_literal", role = "literal", type = "nil" },
      { node = "simple_identifier", role = "identifier" },
      { node = "type_identifier", role = "identifier" },
      -- One node for `Store`, `Box<Store>` and `Shop.Store` (not read).
      { node = "user_type", role = "annotation", form = "generic", name = "type_identifier", arguments = "type_arguments" },
      { node = "type_annotation", role = "annotation", form = "wrapper" },
      { node = "optional_type", role = "annotation", form = "optional" },
      { node = "array_type", role = "annotation", form = "array" },
      { node = "dictionary_type", role = "annotation", form = "generic", type = "Dictionary" },

      -- `let a = x, b: T = y`: each name with the annotation and value after it.
      {
        node = "property_declaration",
        role = "binding",
        name = "name/bound_identifier",
        annotation = "type_annotation",
        value = "value",
        modifier = "static",
      },
      { node = "protocol_property_declaration", role = "field", name = "name/bound_identifier", annotation = "type_annotation" },
      -- `let (a, b) = pair`, `case let .some(x)`: names, not known what.
      { node = "pattern", role = "declares", names = "simple_identifier" },
      { node = "assignment", role = "binding", name = "target/*", value = "result", assign = true },
      { node = "directly_assignable_expression", role = "transparent" },
      { node = "parameter", role = "parameter", name = "name", annotation = ":", value = "default_value" },
      { node = "lambda_parameter", role = "parameter", name = "name", annotation = ":" },
      { node = "for_statement", role = "declares", name = "item", value = "collection", body = "statements" },
      -- `if let a = x, let b = y { }`: each what follows its `=`, never nil, in
      -- force in the block; `guard`'s after it.
      { node = "if_statement", role = "declares", name = "bound_identifier", present = "condition", body = "statements" },
      { node = "while_statement", role = "declares", name = "bound_identifier", present = "condition", body = "statements" },
      { node = "guard_statement", role = "declares", name = "bound_identifier", present = "condition" },

      {
        node = "function_declaration",
        role = "function",
        name = "name",
        parameters = "parameter",
        result = "->",
        body = "body",
        type_parameters = "type_parameters",
        modifier = "static",
      },
      {
        node = "protocol_function_declaration",
        role = "function",
        name = "name",
        parameters = "parameter",
        result = "->",
        type_parameters = "type_parameters",
        modifier = "static",
      },
      { node = "init_declaration", role = "function", parameters = "parameter", body = "body" },
      {
        node = "lambda_literal",
        role = "function",
        parameters = "type/lambda_function_type_parameters",
        result = "type/->",
        body = "statements",
      },
      { node = "function_body", role = "scope" },
      { node = "statements", role = "scope" },
      { node = "computed_property", role = "scope" },
      { node = "switch_entry", role = "scope" },
      { node = "catch_block", role = "scope" },
      { node = "control_transfer_statement", role = "return", operators = { "return" } },

      {
        node = "class_declaration",
        role = "class",
        name = "name",
        body = "body",
        extends = "inheritance_specifier",
        type_parameters = "type_parameters",
      },
      { node = "protocol_declaration", role = "class", name = "name", body = "body", extends = "inheritance_specifier" },

      { node = "self_expression", role = "self" },
      {
        node = "navigation_expression",
        role = "member",
        object = "target",
        property = "suffix/suffix",
        optional = true,
        operators = { "?" },
      },
      { node = "call_expression", role = "call", callee = "*", arguments = "call_suffix/value_arguments" },
      -- `find(id: x)`: the label is no name read.
      { node = "value_argument", role = "transparent", value = "value" },
      { node = "postfix_expression", role = "transparent", field = "operation", operators = { "!" }, present = "!" },
      { node = "nil_coalescing_expression", role = "branch", alternatives = { "value", "if_nil" }, present = "value" },
      { node = "ternary_expression", role = "branch", alternatives = { "if_true", "if_false" } },
      -- `try x`, `try! x`; `try? x` is an optional of it.
      { node = "try_expression", role = "transparent", value = "expr", field = "try_operator", operators = { "try", "try!" } },
      { node = "await_expression", role = "transparent" },
      {
        node = "as_expression",
        role = "cast",
        annotation = "name",
        value = "expr",
        optional = true,
        field = "as_operator",
        operators = { "as?" },
      },
    },
  },
}
