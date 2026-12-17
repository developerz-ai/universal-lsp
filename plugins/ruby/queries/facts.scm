; Extraction facts for Ruby, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(call
  method: (identifier) @_m (#any-of? @_m "require" "require_relative" "load")
  arguments: (argument_list . (string (string_content) @import.source))) @import
(class superclass: (superclass (constant) @name)) @reference.inherit
(class superclass: (superclass (scope_resolution name: (constant) @name))) @reference.inherit
; `include Comparable`, `extend Shop::Finders if x`: in a class body, or in
; `X = Struct.new do`, the includer has a name. Under a condition (`if x`,
; in an `if`, `unless` or `case`) the class may not have it: guarded.
[
  (class body: (body_statement [
    (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit
    (_ body: (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded)
    (_ (then (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded))
    (case (when body: (then (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded)))
  ]))
  (module body: (body_statement [
    (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit
    (_ body: (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded)
    (_ (then (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded))
    (case (when body: (then (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded)))
  ]))
  (singleton_class body: (body_statement [
    (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit
    (_ body: (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded)
    (_ (then (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded))
    (case (when body: (then (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded)))
  ]))
]
(assignment
  left: (constant)
  right: (call
    receiver: (constant) @_base (#any-of? @_base "Class" "Module" "Struct" "Data")
    block: (_ body: (_ (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit))))
; Anywhere else it has none: `Class.new { include M }`, `base.extend(M)`, a script,
; a spec's block.
(call
  method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
  arguments: (argument_list
    [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.unnamed
(call
  receiver: [(constant) @name (scope_resolution name: (constant) @name)]
  method: (identifier) @_new (#eq? @_new "new")) @reference.instantiate
(assignment left: (identifier) @name) @reference.write
; `x.level = v` calls `level=` (plugin.lua `setter_suffix`).
(assignment left: (call method: (identifier) @name)) @reference.write
(left_assignment_list (call method: (identifier) @name)) @reference.write
; `x.level += 1` calls `level`, then `level=`.
(operator_assignment left: (call method: (identifier) @name)) @reference.write.also

; Instance and class variables belong to the class, whichever method sets them.
(assignment left: [(instance_variable) (class_variable)] @name) @definition.field.member
(assignment left: (left_assignment_list
  [(instance_variable) (class_variable)] @name @definition.field.member))
(operator_assignment
  left: [(instance_variable) (class_variable)] @name) @definition.field.member
(assignment left: [(instance_variable) (class_variable)] @name) @reference.write
[(instance_variable) (class_variable)] @name @reference.read

; Constants; `Info = Struct.new(...) do` defines a class.
((assignment left: (constant) @name right: (_) @_value) @definition.constant
  (#not-match? @_value "^(::)?(Struct|Class|Data|Module)\\.(new|define)\\b"))
(assignment
  left: (constant) @name
  right: (call
    receiver: [(constant) (scope_resolution name: (constant))] @_base
      (#any-of? @_base "Struct" "Class" "Data" "::Struct" "::Class" "::Data")
    method: (identifier) @_new (#any-of? @_new "new" "define"))) @definition.class
(assignment
  left: (constant) @name
  right: (call
    receiver: (constant) @_base (#eq? @_base "Module")
    method: (identifier) @_new (#eq? @_new "new"))) @definition.module

; `define_method(:area) { ... }` defines the method `area`.
((call
  !receiver
  method: (identifier) @_m (#eq? @_m "define_method")
  arguments: (argument_list . [
    (simple_symbol) @name
    (string . (string_content) @name .)
  ])) @definition.method
  (#strip! @name "^:"))

; `alias_method :length, :size` defines the method `length`.
((call
  !receiver
  method: (identifier) @_m (#eq? @_m "alias_method")
  arguments: (argument_list . (simple_symbol) @name)) @definition.method
  (#strip! @name "^:"))

; `class Admin::UsersController`, `class A::B::C::D`: the path before the name
; is its owner. `class ::A::B::Thing`, `class ::Thing`: one that starts with
; `::` is the path from the root, whatever module the line is written in.
(class
  name: (scope_resolution scope: (_) @qualifier name: (constant) @name)) @definition.class
(module
  name: (scope_resolution scope: (_) @qualifier name: (constant) @name)) @definition.module
(class
  name: (scope_resolution !scope "::" @qualifier name: (constant) @name)) @definition.class
(module
  name: (scope_resolution !scope "::" @qualifier name: (constant) @name)) @definition.module

; `$verbose = false` at the top of a file declares the global.
(program (assignment left: (global_variable) @name) @definition.variable)

; `attr_accessor :realm` defines the method `realm`.
((call
  !receiver
  method: (identifier) @_attr (#any-of? @_attr "attr_reader" "attr_accessor")
  arguments: (argument_list (simple_symbol) @name @definition.method))
  (#strip! @name "^:"))
((call
  !receiver
  method: (identifier) @_attr (#any-of? @_attr "attr_writer" "attr_accessor")
  arguments: (argument_list (simple_symbol) @name @definition.method.setter))
  (#strip! @name "^:"))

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
