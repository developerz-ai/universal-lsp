-- The official Java plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- Import resolution is native (analysis/src/resolve: the package path under
-- src/main/java, src/test/java or the root), so `imports` declares the import
-- form only.
return {
  name = "java",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Java 21 (JUnit, Spring)",

  languages = {
    { id = "java", extensions = { ".java" } },
  },

  grammar = { official = "java" },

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
      { token = "protected", visibility = "protected" },
      { token = "private", visibility = "private" },
      { token = "static", modifiers = { "static" } },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "final", modifiers = { "final" } },
    },
  },

  scopes = {
    scopes = {
      "program", "class_body", "interface_body", "enum_body", "record_declaration",
      "method_declaration", "constructor_declaration", "compact_constructor_declaration",
      "lambda_expression", "block", "for_statement", "enhanced_for_statement", "catch_clause",
      "try_with_resources_statement", "switch_rule", "switch_block_statement_group",
    },
    definitions = {
      { node = "class_declaration", kind = "class" },
      { node = "interface_declaration", kind = "interface" },
      { node = "enum_declaration", kind = "enum" },
      { node = "record_declaration", kind = "class" },
      { node = "annotation_type_declaration", kind = "class" },
      { node = "method_declaration", kind = "method" },
      { node = "constructor_declaration", kind = "method" },
      { node = "compact_constructor_declaration", kind = "method" },
      { node = "enum_constant", kind = "enum_member" },
    },
    references = { "identifier", "type_identifier" },
  },

  imports = { nodes = { "import_declaration" } },

  receivers = {
    -- Java has no free functions: `a.b()` is a member of `a`, never a call to
    -- a bare `b` in another file, even when `a`'s type is not yet known.
    declarations = "type_name", implicit_self = true, directory_package = true, unseen_names = "package",
    members_only = true,
  },

  -- JUnit 4/5, TestNG.
  test_markers = {
    files = { "src/test/**/*.java", "**/*Test.java", "**/*Tests.java", "**/*IT.java" },
    annotations = { "Test", "ParameterizedTest", "RepeatedTest", "TestFactory", "TestTemplate" },
  },

  entrypoints = {
    functions = { "main" },
  },

  frameworks = {
    -- @GetMapping("/users/{id}") on the handler method; @RequestMapping on the class.
    {
      name = "spring",
      detect = { "pom.xml", "build.gradle", "build.gradle.kts" },
      routes = {
        { calls = { "GetMapping" }, method = "GET" },
        { calls = { "PostMapping" }, method = "POST" },
        { calls = { "PutMapping" }, method = "PUT" },
        { calls = { "PatchMapping" }, method = "PATCH" },
        { calls = { "DeleteMapping" }, method = "DELETE" },
        -- Annotation processing: the stereotype on the class declares the
        -- base path, the mapping on the handler the method path. Both are
        -- literal captures in facts.scm; the same handler may be reached by
        -- @GetMapping and by @RequestMapping.
        { calls = { "RequestMapping" } },
      },
    },
    -- JAX-RS: @Path("/users") on the class and @Path("/{id}") on the
    -- handler. facts.scm captures the string of both; the HTTP verb
    -- annotations (@GET, @POST, ...) carry no route literal, so they are not
    -- declared as routes here (a route with no literal is not resolvable).
    { name = "jax-rs", routes = { { calls = { "Path" } } } },
  },

  completion = {
    keywords = {
      "abstract", "assert", "boolean", "break", "byte", "case", "catch", "char", "class", "const",
      "continue", "default", "do", "double", "else", "enum", "extends", "final", "finally",
      "float", "for", "if", "implements", "import", "instanceof", "int", "interface", "long",
      "native", "new", "package", "permits", "private", "protected", "public", "record",
      "return", "sealed", "short", "static", "strictfp", "super", "switch", "synchronized",
      "this", "throw", "throws", "transient", "try", "var", "void", "volatile", "while",
      "yield", "true", "false", "null",
    },
    snippets = {
      { label = "class", body = "public class ${1:Name} {\n\t$0\n}" },
      { label = "main", body = "public static void main(String[] args) {\n\t$0\n}" },
      { label = "test", body = "@Test\nvoid ${1:name}() {\n\t$0\n}" },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "System.getenv" } },
    -- `@Table(name = "users")` is an annotation, matched in facts.scm.
  },

  -- Tier 3: the declared types of locals, fields, parameters and results;
  -- `var` from its value; `new`; members through `this` and, for a field
  -- this class declares, without it; static members through the class.
  -- Overloads, inherited or interface members from another file, anonymous
  -- classes and wildcard bounds are unknown. Type parameters are variables
  -- in the class/method scope that declares them: a method may return its
  -- own `T`, and `new Box<Store>()` binds the explicit arguments.
  types = {
    style = "typescript",
    opaque = { "var" },
    primitives = { "String", "int", "long", "short", "byte", "char", "float", "double", "boolean" },
    array_type = "Array",
    -- `Optional<T>` flows the value type through a union with null.
    nullish = { "null" },
    optional_type = "Optional",
    nodes = {
      { node = "decimal_integer_literal", role = "literal", type = "long", modifier = "l" },
      { node = "decimal_integer_literal", role = "literal", type = "int" },
      { node = "decimal_floating_point_literal", role = "literal", type = "float", modifier = "f" },
      { node = "decimal_floating_point_literal", role = "literal", type = "double" },
      { node = "string_literal", role = "literal", type = "String" },
      { node = "character_literal", role = "literal", type = "char" },
      { node = "true", role = "literal", type = "boolean" },
      { node = "false", role = "literal", type = "boolean" },
      { node = "identifier", role = "identifier" },
      -- A class's name: the type in an annotation, the class in `new Store()`.
      { node = "type_identifier", role = "identifier" },
      -- An identifier in a type position is a nominal type unless it is a
      -- type variable bound by the enclosing declaration; the engine reads
      -- `type_parameters` on `class`/`function` to tell the two apart.
      { node = "type_identifier", role = "annotation", form = "named" },
      -- Qualified types (`java.util.List`) and type variables (`T` in
      -- `class Box<T>`) are handled by the engine's class/function
      -- `type_parameters` above, which binds `T` in its declaring scope.
      -- A `scoped_type_identifier` has no `name` field, and `text()` of one is
      -- the whole qualified path, so declaring a `named` row would bind the
      -- wrong symbol. Bounded wildcards (`? extends T`) are unknown too:
      -- no row: degrade to unknown, never wrong.
      { node = "integral_type", role = "annotation", form = "primitive" },
      { node = "floating_point_type", role = "annotation", form = "primitive" },
      { node = "boolean_type", role = "annotation", form = "primitive" },
      { node = "void_type", role = "annotation", form = "primitive" },
      -- `null_literal` has no row: a bare `null` is unknown, and the null arm
      -- a member read through `Optional<T>` keeps comes from `nullish` above.
      { node = "generic_type", role = "annotation", form = "generic" },
      { node = "array_type", role = "annotation", form = "array", arguments = "dimensions" },
      -- `Store a = x, b;`: the type is the declaration's, each name a declarator.
      { node = "local_variable_declaration", role = "binding", names = "variable_declarator", annotation = "type" },
      {
        node = "field_declaration",
        role = "binding",
        names = "variable_declarator",
        annotation = "type",
        modifier = "static",
      },
      { node = "variable_declarator", role = "binding", name = "name", value = "value" },
      { node = "formal_parameter", role = "parameter", name = "name", annotation = "type" },
      -- `String... names` and an explicit `Outer this` receiver have no `@type`
      -- or `@name` fields in the grammar: their type child is an unnamed
      -- `type_identifier`. No row: degrade to unknown, never invent an arity.
      -- The `type_identifier` identifier rule still binds the declared name.
      -- The iterable (`value`) is read first; the loop variable has its
      -- declared type in the `body`, and ends with it.
      {
        node = "enhanced_for_statement",
        role = "declares",
        name = "name",
        annotation = "type",
        value = "value",
        body = "body",
      },
      -- A pattern variable lives where its match is proven: flow the rows
      -- cannot follow, so no type. A resource has its declared type.
      { node = "instanceof_expression", role = "declares", name = "name" },
      { node = "type_pattern", role = "declares", names = "identifier" },
      { node = "record_pattern_component", role = "declares", names = "identifier" },
      { node = "resource", role = "declares", name = "name", annotation = "type", value = "value" },
      { node = "catch_formal_parameter", role = "declares", name = "name" },
      { node = "catch_clause", role = "scope" },
      -- The resources and the body: `catch` and `finally` come after `body`
      -- and never see a resource.
      { node = "try_with_resources_statement", role = "scope", body = "body" },
      {
        node = "method_declaration",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "type",
        body = "body",
        type_parameters = "type_parameters",
        modifier = "static",
      },
      { node = "constructor_declaration", role = "function", name = "name", parameters = "parameters", body = "body" },
      { node = "lambda_expression", role = "function", parameters = "parameters", body = "body" },
      { node = "block", role = "scope" },
      { node = "constructor_body", role = "scope" },
      { node = "for_statement", role = "scope" },
      { node = "return_statement", role = "return" },
      {
        node = "class_declaration",
        role = "class",
        name = "name",
        body = "body",
        extends = "superclass",
        type_parameters = "type_parameters",
      },
      {
        node = "interface_declaration",
        role = "class",
        name = "name",
        body = "body",
        extends = "extends_interfaces",
        type_parameters = "type_parameters",
      },
      { node = "enum_declaration", role = "class", name = "name", body = "body" },
      { node = "record_declaration", role = "class", name = "name", body = "body" },
      { node = "this", role = "self" },
      { node = "field_access", role = "member", object = "object", property = "field" },
      -- `a.b(x)` is one node: `object` the receiver, `property` the method.
      { node = "method_invocation", role = "call", object = "object", property = "name", arguments = "arguments" },
      -- `new Box<Store>()`: the explicit arguments live on the `generic_type`
      -- child, annotated by the `generic_type` row above; the creation node
      -- itself has no `type_arguments` field, so none is declared here.
      { node = "object_creation_expression", role = "construct", callee = "type", arguments = "arguments" },
      { node = "cast_expression", role = "cast", annotation = "type", value = "value" },
      { node = "parenthesized_expression", role = "transparent" },
      { node = "array_access", role = "index", object = "array" },
      {
        node = "binary_expression",
        role = "operator",
        field = "operator",
        operators = { "==", "!=", "<", "<=", ">", ">=", "&&", "||" },
        type = "boolean",
      },
    },
  },
}
