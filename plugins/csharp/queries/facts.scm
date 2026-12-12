; Extraction facts for C#, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; The file-scoped form leaves sibling definitions outside the namespace node.
(file_scoped_namespace_declaration name: (_) @file.package)

; using System.Collections.Generic; — a namespace, never a file. An alias,
; `using Json = System.Text.Json.JsonSerializer;`, binds its name.
(using_directive . [(identifier) (qualified_name)] @import.source .) @import
(using_directive
  name: (identifier) @import.name
  "=" [(identifier) (qualified_name)] @import.source) @import

; xUnit / NUnit / MSTest: an attributed method is a test.
(method_declaration
  (attribute_list
    (attribute name: (identifier) @_a (#any-of? @_a "Fact" "Theory" "Test" "TestCase" "TestMethod")))
  name: (identifier) @name) @test

; Routes. ASP.NET Core: [HttpGet("{id}")], [Route("api/users")];
; minimal APIs: app.MapGet("/users/{id}", handler).
(attribute
  name: (identifier) @_a
    (#any-of? @_a "HttpGet" "HttpPost" "HttpPut" "HttpPatch" "HttpDelete" "Route")
  (attribute_argument_list . (attribute_argument (string_literal) @literal.route)))
(invocation_expression
  function: (member_access_expression
    expression: (identifier) @_app (#eq? @_app "app")
    name: (identifier) @_m
      (#any-of? @_m "MapGet" "MapPost" "MapPut" "MapPatch" "MapDelete" "Map"))
  arguments: (argument_list . (argument (string_literal) @literal.route)))

; Environment variables: Environment.GetEnvironmentVariable("X").
(invocation_expression
  function: (member_access_expression
    expression: (identifier) @_e (#eq? @_e "Environment")
    name: (identifier) @_g (#eq? @_g "GetEnvironmentVariable"))
  arguments: (argument_list . (argument (string_literal) @literal.env_var)))
