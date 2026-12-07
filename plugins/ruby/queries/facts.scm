; Extraction facts for Ruby, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(call
  method: (identifier) @_m (#any-of? @_m "require" "require_relative" "load")
  arguments: (argument_list . (string (string_content) @import.source))) @import
(class superclass: (superclass (constant) @name)) @reference.inherit
(class superclass: (superclass (scope_resolution name: (constant) @name))) @reference.inherit
(call
  method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
  arguments: (argument_list (constant) @name)) @reference.inherit
(call receiver: (constant) @name method: (identifier) @_new (#eq? @_new "new")) @reference.instantiate
(assignment left: (identifier) @name) @reference.write

; RSpec, minitest/test-unit.
(call
  method: (identifier) @_m (#any-of? @_m "describe" "context")
  arguments: (argument_list . [(string) (constant) (scope_resolution)] @name)) @test.suite
(call
  method: (identifier) @_m (#any-of? @_m "it" "specify" "test")
  arguments: (argument_list . (string) @name)) @test
((method name: (identifier) @name) @test (#match? @name "^test_"))

; Routes. config/routes.rb and Sinatra: get "/users/:id", to: "users#show".
(call
  !receiver
  method: (identifier) @_verb (#any-of? @_verb "get" "post" "put" "patch" "delete" "match")
  arguments: (argument_list . (string) @literal.route))

; Environment variables: ENV["X"], ENV.fetch("X").
(element_reference
  object: (constant) @_env (#eq? @_env "ENV")
  .
  (string) @literal.env_var)
(call
  receiver: (constant) @_env (#eq? @_env "ENV")
  method: (identifier) @_m (#any-of? @_m "fetch" "key?")
  arguments: (argument_list . (string) @literal.env_var))

; SQL table names: self.table_name = "users".
(assignment
  left: (call
    receiver: (self)
    method: (identifier) @_t (#eq? @_t "table_name"))
  right: (string) @literal.sql_table)
