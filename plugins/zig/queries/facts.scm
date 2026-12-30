; Extraction facts for Zig, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; const name = @import("file.zig"); a package name ("std") stays unresolved.
(variable_declaration
  (identifier) @import.name
  (builtin_function
    (builtin_identifier) @_b (#eq? @_b "@import")
    (arguments (string (string_content) @import.source)))) @import

; test "name" { ... }
(test_declaration
  (string (string_content) @name)) @test

; Environment variables: std.posix.getenv("X"),
; std.process.getEnvVarOwned(allocator, "X").
(call_expression
  function: (field_expression
    object: (field_expression member: (identifier) @_p (#eq? @_p "posix"))
    member: (identifier) @_f (#eq? @_f "getenv"))
  .
  (string) @literal.env_var)
(call_expression
  function: (field_expression
    object: (field_expression member: (identifier) @_p (#eq? @_p "process"))
    member: (identifier) @_f (#any-of? @_f "getEnvVarOwned" "hasEnvVar"))
  .
  (_)
  .
  (string) @literal.env_var)

; A program starts with it.
(source_file
  (function_declaration "pub" name: (identifier) @definition.implicit)
  (#eq? @definition.implicit "main"))
