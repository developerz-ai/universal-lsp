-- The official C# plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
-- queries/tags.scm is the grammar's, widened to structs, enums, records,
-- properties, constructors, parameter and return types.
--
-- An ordinary `using` names a namespace that can span many project files.
-- Type aliases resolve to declarations by their qualified names.
return {
  name = "csharp",
  version = "0.1.0",
  engine = ">=0.0",
  description = "C# (xUnit, NUnit, MSTest, ASP.NET Core)",

  languages = {
    { id = "csharp", extensions = { ".cs", ".csx" }, aliases = { "cs" } },
  },

  grammar = { official = "csharp" },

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
      { token = "static", modifiers = { "static" } },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "async", modifiers = { "async" } },
      { token = "override", modifiers = { "override" } },
      { token = "virtual", modifiers = { "virtual" } },
      { token = "sealed", modifiers = { "final" } },
      { token = "readonly", modifiers = { "readonly" } },
      { token = "const", modifiers = { "const" } },
    },
  },

  scopes = {
    scopes = {
      "compilation_unit", "namespace_declaration", "declaration_list", "class_declaration",
      "struct_declaration", "record_declaration", "delegate_declaration", "operator_declaration",
      "indexer_declaration", "method_declaration", "constructor_declaration",
      "local_function_statement", "accessor_declaration", "lambda_expression",
      "anonymous_method_expression", "block", "for_statement", "foreach_statement",
      "catch_clause", "using_statement", "switch_section", "switch_expression_arm",
      "query_expression",
    },
    definitions = {
      { node = "class_declaration", kind = "class" },
      { node = "record_declaration", kind = "class" },
      { node = "struct_declaration", kind = "struct" },
      { node = "interface_declaration", kind = "interface" },
      { node = "enum_declaration", kind = "enum" },
      { node = "enum_member_declaration", kind = "enum_member" },
      { node = "delegate_declaration", kind = "type_alias" },
      { node = "method_declaration", kind = "method" },
      { node = "constructor_declaration", kind = "method" },
      { node = "local_function_statement", kind = "function" },
      { node = "property_declaration", kind = "property" },
      { node = "variable_declarator", kind = "variable" },
      { node = "parameter", kind = "variable" },
      { node = "foreach_statement", name = "left", kind = "variable" },
      { node = "catch_declaration", kind = "variable" },
    },
    references = { "identifier" },
  },

  imports = { nodes = { "using_directive" } },

  -- `UserRepo repo`, `var r = new UserRepo()`; a bare `Show()` in a class is `this.Show()`.
  receivers = { declarations = "type_name", implicit_self = true, unseen_names = "namespace" },

  -- xUnit, NUnit, MSTest.
  test_markers = {
    files = { "**/*Tests.cs", "**/*Test.cs", "tests/**/*.cs", "test/**/*.cs" },
    annotations = { "Fact", "Theory", "Test", "TestCase", "TestMethod", "DataTestMethod" },
  },

  entrypoints = { files = { "Program.cs" }, functions = { "Main" } },

  frameworks = {
    -- [HttpGet("{id}")] on the action, [Route("api/users")] on the controller;
    -- minimal APIs: app.MapGet("/users/{id}", handler).
    {
      name = "aspnetcore",
      detect = { "Program.cs", "Startup.cs" },
      routes = {
        { calls = { "HttpGet", "app.MapGet", "group.MapGet" }, method = "GET" },
        { calls = { "HttpPost", "app.MapPost", "group.MapPost" }, method = "POST" },
        { calls = { "HttpPut", "app.MapPut", "group.MapPut" }, method = "PUT" },
        { calls = { "HttpPatch", "app.MapPatch", "group.MapPatch" }, method = "PATCH" },
        { calls = { "HttpDelete", "app.MapDelete", "group.MapDelete" }, method = "DELETE" },
        { calls = { "Route", "app.Map" } },
      },
    },
  },

  completion = {
    keywords = {
      "abstract", "as", "async", "await", "base", "bool", "break", "byte", "case", "catch",
      "char", "class", "const", "continue", "decimal", "default", "delegate", "do", "double",
      "else", "enum", "event", "explicit", "extern", "false", "finally", "float", "for",
      "foreach", "get", "global", "goto", "if", "implicit", "in", "init", "int", "interface",
      "internal", "is", "lock", "long", "nameof", "namespace", "new", "null", "object",
      "operator", "out", "override", "params", "partial", "private", "protected", "public",
      "readonly", "record", "ref", "required", "return", "sealed", "set", "short", "static",
      "string", "struct", "switch", "this", "throw", "true", "try", "typeof", "using", "var",
      "virtual", "void", "when", "where", "while", "with", "yield",
    },
    snippets = {
      { label = "class", body = "public class ${1:Name}\n{\n\t$0\n}" },
      { label = "prop", body = "public ${1:string} ${2:Name} { get; set; }" },
      { label = "foreach", body = "foreach (var ${1:item} in ${2:items})\n{\n\t$0\n}" },
      { label = "fact", body = "[Fact]\npublic void ${1:Name}()\n{\n\t$0\n}" },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "Environment.GetEnvironmentVariable" } },
    -- EF Core: modelBuilder.Entity<User>().ToTable("users"), [Table("users")].
    { kind = "sql_table", calls = { "ToTable", "Table" } },
  },
}
