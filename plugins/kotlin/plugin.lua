-- The official Kotlin plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
-- queries/tags.scm is authored here: fwcd/tree-sitter-kotlin ships none.
--
-- Import resolution is native and shared with Java (analysis/src/resolve: the
-- package path, `.kt` or `.java`), so `imports` declares the import form only.
return {
  name = "kotlin",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Kotlin (JUnit, Spring, Ktor)",

  languages = {
    { id = "kotlin", extensions = { ".kt", ".kts" }, aliases = { "kt" } },
  },

  grammar = { official = "kotlin" },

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
      { token = "internal", visibility = "internal" },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "override", modifiers = { "override" } },
      { token = "suspend", modifiers = { "async" } },
      { token = "const", modifiers = { "const" } },
    },
  },

  -- The grammar has no fields, so `scopes.definitions` (which reads a name
  -- field) cannot be stated; queries/locals.scm states the bindings instead.
  scopes = {
    scopes = {
      "source_file", "class_declaration", "class_body", "enum_class_body",
      "secondary_constructor", "function_declaration", "anonymous_function", "lambda_literal",
      "anonymous_initializer", "getter", "setter", "for_statement", "catch_block",
      "when_expression", "control_structure_body",
    },
    references = { "simple_identifier", "type_identifier" },
  },

  imports = { nodes = { "import_header" } },

  -- `val c = Circle(2.0)` constructs: Kotlin has no `new`.
  receivers = {
    constructions = { "type_call" }, implicit_self = true, directory_package = true, unseen_names = "package",
  },

  -- JUnit / kotlin.test.
  test_markers = {
    files = { "src/test/**/*.kt", "**/src/*Test/**/*.kt", "**/*Test.kt" },
    annotations = { "Test", "ParameterizedTest" },
  },

  entrypoints = { functions = { "main" } },

  frameworks = {
    -- @GetMapping("/users/{id}") on the handler; @RequestMapping on the class.
    {
      name = "spring",
      detect = { "build.gradle.kts", "build.gradle", "pom.xml" },
      routes = {
        { calls = { "GetMapping" }, method = "GET" },
        { calls = { "PostMapping" }, method = "POST" },
        { calls = { "PutMapping" }, method = "PUT" },
        { calls = { "PatchMapping" }, method = "PATCH" },
        { calls = { "DeleteMapping" }, method = "DELETE" },
        { calls = { "RequestMapping" } },
      },
    },
    -- routing { get("/users/{id}") { ... } }: the handler is the trailing lambda.
    {
      name = "ktor",
      detect = { "build.gradle.kts", "build.gradle" },
      routes = {
        { calls = { "get" }, method = "GET" },
        { calls = { "post" }, method = "POST" },
        { calls = { "put" }, method = "PUT" },
        { calls = { "patch" }, method = "PATCH" },
        { calls = { "delete" }, method = "DELETE" },
        { calls = { "route" } },
      },
    },
  },

  completion = {
    keywords = {
      "abstract", "actual", "annotation", "as", "break", "by", "catch", "class", "companion",
      "const", "constructor", "continue", "crossinline", "data", "do", "else", "enum", "expect",
      "external", "false", "final", "finally", "for", "fun", "get", "if", "import", "in",
      "infix", "init", "inline", "inner", "interface", "internal", "is", "lateinit", "noinline",
      "null", "object", "open", "operator", "out", "override", "package", "private",
      "protected", "public", "reified", "return", "sealed", "set", "super", "suspend",
      "tailrec", "this", "throw", "true", "try", "typealias", "val", "value", "var", "vararg",
      "when", "where", "while",
    },
    snippets = {
      { label = "fun", body = "fun ${1:name}(${2}) {\n\t$0\n}" },
      { label = "data class", body = "data class ${1:Name}(val ${2:field}: ${3:String})" },
      { label = "main", body = "fun main() {\n\t$0\n}" },
      { label = "test", body = "@Test\nfun ${1:name}() {\n\t$0\n}" },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "System.getenv" } },
    -- @Table(name = "users") and Exposed's Table("users"): matched in facts.scm.
  },
}
