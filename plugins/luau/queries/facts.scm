; Extraction facts for Luau, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(function_declaration
  name: (dot_index_expression table: (_) @qualifier field: (identifier) @name)) @definition.function
(function_declaration
  name: (method_index_expression table: (_) @qualifier method: (identifier) @name)) @definition.method

; local Money = require("./money"). A Roblox instance path
; (require(script.Parent.Money)) is not a string and is left out.
(variable_declaration
  (assignment_statement
    (variable_list . name: (identifier) @import.name)
    (expression_list . value: (function_call
      name: (identifier) @_r (#eq? @_r "require")
      arguments: (arguments . (string content: (string_content) @import.source)))))) @import

; TestEZ / jest-lua.
(function_call
  name: (identifier) @_f (#eq? @_f "describe")
  arguments: (arguments . (string content: (string_content) @name))) @test.suite
(function_call
  name: (identifier) @_f (#any-of? @_f "it" "test")
  arguments: (arguments . (string content: (string_content) @name))) @test
