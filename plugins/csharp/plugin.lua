-- The official C# plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
-- queries/tags.scm is the grammar's, widened to structs, enums, records,
-- properties, constructors, parameter and return types.
--
-- `using` names a namespace, not a file: a namespace spans any files of the
-- project. So imports carry no resolvers, and cross-file names resolve by the
-- workspace's unique definitions.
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
      "compilation_unit", "namespace_declaration", "declaration_list", "method_declaration",
      "constructor_declaration", "local_function_statement", "accessor_declaration",
      "lambda_expression", "block", "for_statement", "foreach_statement", "catch_clause",
      "using_statement", "switch_section",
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
  receivers = { declarations = "type_name", implicit_self = true },

  -- xUnit, NUnit, MSTest.
  test_markers = {
    files = { "**/*Tests.cs", "**/*Test.cs", "tests/**/*.cs", "test/**/*.cs" },
    annotations = { "Fact", "Theory", "Test", "TestCase", "TestMethod" },
  },

  entrypoints = { files = { "Program.cs" }, functions = { "Main" } },

  frameworks = {
    -- [HttpGet("{id}")] on the action, [Route("api/users")] on the controller;
    -- minimal APIs: app.MapGet("/users/{id}", handler).
    {
      name = "aspnetcore",
      detect = { "Program.cs", "Startup.cs" },
      routes = {
        { calls = { "HttpGet", "app.MapGet" }, method = "GET" },
        { calls = { "HttpPost", "app.MapPost" }, method = "POST" },
        { calls = { "HttpPut", "app.MapPut" }, method = "PUT" },
        { calls = { "HttpPatch", "app.MapPatch" }, method = "PATCH" },
        { calls = { "HttpDelete", "app.MapDelete" }, method = "DELETE" },
        { calls = { "Route", "app.Map" } },
      },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "Environment.GetEnvironmentVariable" } },
  },
}
