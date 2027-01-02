; Extraction facts for Lua, run after tags.scm (capture vocabulary:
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
(variable_declaration
  (assignment_statement
    (variable_list) @import.names
    (expression_list value: (function_call
      name: (identifier) @_r (#eq? @_r "require")
      arguments: (arguments . (string content: (string_content) @import.source))) @import.part))) @import
; Anywhere else it gives the file no name for the module: `require("a").setup({})`, `M.t = require("a")`,
; `{ t = require("a") }`, `require("a")` alone, which runs it. Of a list of values the statement
; says whether a pattern above has it: `local t = require("a")`, and a file's `return require("a")`.
((function_call
  name: (identifier) @_r (#eq? @_r "require")
  arguments: (arguments . (string content: (string_content) @import.source))) @import
  (#not-has-parent? @import expression_list))
((assignment_statement (expression_list (function_call
  name: (identifier) @_r (#eq? @_r "require")
  arguments: (arguments . (string content: (string_content) @import.source))) @import)) @_set
  (#not-has-parent? @_set variable_declaration))
((return_statement (expression_list (function_call
  name: (identifier) @_r (#eq? @_r "require")
  arguments: (arguments . (string content: (string_content) @import.source))) @import)) @_return
  (#not-has-parent? @_return chunk))
(return_statement (expression_list (_) (function_call
  name: (identifier) @_r (#eq? @_r "require")
  arguments: (arguments . (string content: (string_content) @import.source))) @import))
(return_statement (expression_list (function_call
  name: (identifier) @_r (#eq? @_r "require")
  arguments: (arguments . (string content: (string_content) @import.source))) @import (_)))
(for_generic_clause (expression_list (function_call
  name: (identifier) @_r (#eq? @_r "require")
  arguments: (arguments . (string content: (string_content) @import.source))) @import))
; `pcall(require, "a")`, of a module that may be missing; `vim.npcall` of Neovim, `vim.F.npcall` of an
; older one. What the call gives for the module is its second value, and no name here either. What
; any other function does with a `require` that it is given is not known.
((function_call
  name: (_) @_p (#any-of? @_p "pcall" "vim.npcall" "vim.F.npcall")
  arguments: (arguments
    . (identifier) @_r (#eq? @_r "require")
    . (string content: (string_content) @import.source))) @import)
(assignment_statement (variable_list name: (identifier) @name)) @reference.write
; `count = 2` with a parameter or local `count` around it writes that, not an outer `count`.
(assignment_statement (variable_list name: (identifier) @reference.local))

; busted.
(function_call
  name: (identifier) @_f (#eq? @_f "describe")
  arguments: (arguments . (string content: (string_content) @name))) @test.suite
(function_call
  name: (identifier) @_f (#eq? @_f "it")
  arguments: (arguments . (string content: (string_content) @name))) @test

; Environment variables: os.getenv("X").
(function_call
  name: (dot_index_expression
    table: (identifier) @_os (#eq? @_os "os")
    field: (identifier) @_g (#eq? @_g "getenv"))
  arguments: (arguments . (string) @literal.env_var))

; `{ start = function() end }` and `M.x = function() end` are fields: no bare
; name reaches them.
(table_constructor (field
  name: (identifier) @name
  value: (function_definition))) @definition.method
(assignment_statement
  (variable_list . name: (dot_index_expression table: (_) @qualifier field: (identifier) @name))
  (expression_list . value: (function_definition))) @definition.function
; `local f = function() end`, or `f = function() end` after `local f`.
((assignment_statement
  (variable_list . name: (identifier) @name)
  (expression_list . value: (function_definition))) @scope.file (#is? local))

; A local of the name is what is called, not a function elsewhere.
(function_call name: (identifier) @reference.local)
; A name used as a value: a constant, a table, a function handed on; and a table's field,
; `M.top`, whose receiver says whose. None where a parameter or a local has the name.
((identifier) @name @reference.read @reference.local
  (#not-has-parent? @name attribute goto_statement label_statement))
((field name: (identifier) @reference.skip) @_field
  (#not-match? @_field "^\\[")) ; `[LIMIT] = 1` reads it
(assignment_statement
  (variable_list name: (dot_index_expression field: (identifier) @name))) @reference.write

; A file's own tables and constants: `local M = {}`, `LIMIT = 8`,
; `local Square = setmetatable({}, Shape)`. Only at the top of the file and only
; a value that says what the name is; `local insert = table.insert` is another
; name for something else, and `require` is an import.
((variable_declaration
  (assignment_statement
    (variable_list . name: (identifier) @name)
    (expression_list . value: [(table_constructor) (string) (number) (true) (false)]))
  @definition.variable) @scope.file
  (#has-parent? @scope.file chunk))
((variable_declaration
  (assignment_statement
    (variable_list . name: (identifier) @name)
    (expression_list . value: (function_call name: (identifier) @_f)))
  @definition.variable) @scope.file
  (#has-parent? @scope.file chunk)
  (#eq? @_f "setmetatable"))
; `local LIMIT <const> = 8`.
((variable_declaration
  (assignment_statement
    (variable_list . name: (identifier) @name attribute: (attribute (identifier) @_const))
    (expression_list . value: [(table_constructor) (string) (number) (true) (false)])))
  @definition.constant
  (#has-parent? @definition.constant chunk)
  (#eq? @_const "const"))
; `LIMIT = 8` declares a global; `n = 1` after `local n = 0` writes the local.
((assignment_statement
  (variable_list . name: (identifier) @name)
  (expression_list . value: [(table_constructor) (string) (number) (true) (false)]))
  @definition.variable
  (#has-parent? @definition.variable chunk)
  (#is-not? local))
; `M.version = "1.0"`, `M.kinds = { ... }`: a field of the table, declared by
; the first assignment of the file.
((assignment_statement
  (variable_list
    . name: (dot_index_expression table: (_) @qualifier field: (identifier) @name))
  (expression_list . value: [(table_constructor) (string) (number) (true) (false)]))
  @definition.field.member
  (#has-parent? @definition.field.member chunk))

; Routes. Lapis: app:get("/users/:id", handler); app:match may name the route first.
(function_call
  name: (method_index_expression
    table: (identifier) @_app (#eq? @_app "app")
    method: (identifier) @route.method
      (#any-of? @route.method "get" "post" "put" "delete" "match"))
  arguments: (arguments
    (string) @route.path (#match? @route.path "^.\/")
    [
      (identifier) @route.handler
      (dot_index_expression field: (identifier) @route.handler)
      (function_definition)
    ]) @definition.route
  (#set! route.text "app :get :post :put :delete :match"))

; A metamethod: `a + b` runs `__add`, however it got into the metatable. No list of them: a version
; and a library each have their own (LuaJIT's `__new`, `__inherited` of MoonScript's classes).
((function_declaration name: [
    (dot_index_expression field: (identifier) @definition.implicit)
    (method_index_expression method: (identifier) @definition.implicit)])
  (#match? @definition.implicit "^__[a-z]+$"))
((assignment_statement
  (variable_list . name: (dot_index_expression field: (identifier) @definition.implicit)))
  (#match? @definition.implicit "^__[a-z]+$"))
((field name: (identifier) @definition.implicit)
  (#match? @definition.implicit "^__[a-z]+$"))
