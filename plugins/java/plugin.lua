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
    declarations = "type_name", implicit_self = true, directory_package = true, unseen_names = "package",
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
        { calls = { "RequestMapping" } },
      },
    },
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
}
