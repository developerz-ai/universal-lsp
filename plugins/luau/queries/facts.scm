; Extraction facts for Luau, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(function_declaration
  name: (dot_index_expression table: (_) @qualifier field: (identifier) @name)) @definition.function
(function_declaration
  name: (method_index_expression table: (_) @qualifier method: (identifier) @name)) @definition.method

; What the file returns is what `require` gives: another module, or a table under the name it has here.
((return_statement
  (expression_list . (function_call
    name: (identifier) @_r (#eq? @_r "require")
    arguments: (arguments . (string content: (string_content) @import.source))) .)) @import.reexport
  (#has-parent? @import.reexport chunk))
((return_statement "return" @import.name
  (expression_list . (identifier) @name .)) @import.reexport
  (#has-parent? @import.reexport chunk))
((return_statement "return" @import.name
  (expression_list . (function_call
    name: (identifier) @_f (#eq? @_f "setmetatable")
    arguments: (arguments . (identifier) @name)) .)) @import.reexport
  (#has-parent? @import.reexport chunk))
; local Money = require("./money"). A Roblox instance path
; (require(script.Parent.Money)) is not a string and is left out.
(variable_declaration
  (assignment_statement
    (variable_list) @import.names
    (expression_list value: (function_call
      name: (identifier) @_r (#eq? @_r "require")
      arguments: (arguments . (string content: (string_content) @import.source))) @import.part))) @import

; TestEZ / jest-lua.
(function_call
  name: (identifier) @_f (#eq? @_f "describe")
  arguments: (arguments . (string content: (string_content) @name))) @test.suite
(function_call
  name: (identifier) @_f (#any-of? @_f "it" "test")
  arguments: (arguments . (string content: (string_content) @name))) @test

; A metamethod: `a + b` runs `__add`, however it got into the metatable.
((function_declaration name: [
    (dot_index_expression field: (identifier) @definition.implicit)
    (method_index_expression method: (identifier) @definition.implicit)])
  (#match? @definition.implicit "^__[a-z]+$"))
((assignment_statement
  (variable_list . name: (dot_index_expression field: (identifier) @definition.implicit)))
  (#match? @definition.implicit "^__[a-z]+$"))
((field name: (identifier) @definition.implicit)
  (#match? @definition.implicit "^__[a-z]+$"))
