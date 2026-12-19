; Extraction facts for C++, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; Shared with C.
(call_expression function: (identifier) @name) @reference.call
(call_expression function: (field_expression field: (field_identifier) @name)) @reference.call
; `f<0>(x)`, `ns::f<T>()`, `x.f<T>()`; the named casts parse as the first.
(call_expression function: (template_function name: (identifier) @name
  (#not-any-of? @name "static_cast" "dynamic_cast" "const_cast" "reinterpret_cast"))) @reference.call
(call_expression function: (qualified_identifier
  name: (template_function name: (identifier) @name))) @reference.call
(call_expression function: (qualified_identifier
  name: (qualified_identifier name: (template_function name: (identifier) @name)))) @reference.call
(call_expression function: (field_expression
  field: (template_method name: (field_identifier) @name))) @reference.call
(preproc_include path: (_) @import.source) @import
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type

(function_definition
  declarator: (function_declarator declarator: [(identifier) (field_identifier)] @name)) @definition.function
(function_definition
  declarator: (function_declarator
    declarator: (qualified_identifier scope: (_) @qualifier name: (_) @name))) @definition.method
(field_declaration_list
  (function_definition
    declarator: (function_declarator declarator: (field_identifier) @name)) @definition.method)
; A specialization is a class beside the one it specializes: its arguments are
; part of its qualified name, and its head is no use of the template.
(class_specifier name: (template_type
    name: (type_identifier) @name arguments: (_) @name.arguments) body: (_)) @definition.class
(struct_specifier name: (template_type
    name: (type_identifier) @name arguments: (_) @name.arguments) body: (_)) @definition.class
(class_specifier name: (qualified_identifier scope: (_) @qualifier
    name: (template_type name: (type_identifier) @name arguments: (_) @name.arguments))
  body: (_)) @definition.class
(struct_specifier name: (qualified_identifier scope: (_) @qualifier
    name: (template_type name: (type_identifier) @name arguments: (_) @name.arguments))
  body: (_)) @definition.class
(namespace_definition name: (namespace_identifier) @name) @definition.module
; C++17 `namespace a::b::c {`: a module per segment, each nested in the one before.
(namespace_definition name: (nested_namespace_specifier) @name.path) @definition.module
; `f()`, `ns::f()`, `a::b::f()`, `a::b::c::f()` (the grammar nests a path to the right).
(call_expression function: (qualified_identifier name: (identifier) @name)) @reference.call
(call_expression function: (qualified_identifier
  name: (qualified_identifier name: (identifier) @name))) @reference.call
(call_expression function: (qualified_identifier
  name: (qualified_identifier name: (qualified_identifier name: (identifier) @name)))) @reference.call
(new_expression type: (type_identifier) @name) @reference.instantiate
(base_class_clause (type_identifier) @name) @reference.inherit
(base_class_clause (template_type name: (type_identifier) @name)) @reference.inherit
(base_class_clause (qualified_identifier name: (type_identifier) @name)) @reference.inherit
(base_class_clause (qualified_identifier
  name: (template_type name: (type_identifier) @name))) @reference.inherit
(base_class_clause (qualified_identifier
  name: (qualified_identifier name: (type_identifier) @name))) @reference.inherit
(enumerator name: (identifier) @name) @definition.constant
; `using Id = unsigned long;`, `template <typename T> using Pile = Stack<T, 8>;`
; and concepts.
(alias_declaration name: (type_identifier) @name) @definition.type
(concept_definition name: (identifier) @name) @definition.type
(init_declarator value: (identifier) @name) @reference.read
(return_statement (identifier) @name) @reference.read
(array_declarator size: (identifier) @name) @reference.read
; `if (b) int x = 0;`: a declaration right after a condition parses as an
; assignment behind an error that holds its type. It writes no `x` outside.
(if_statement (ERROR) . consequence: (expression_statement
  (assignment_expression left: (identifier) @reference.skip)))
(while_statement (ERROR) . body: (expression_statement
  (assignment_expression left: (identifier) @reference.skip)))
(else_clause (ERROR) . (expression_statement
  (assignment_expression left: (identifier) @reference.skip)))
; Using statements, namespace aliases and namespace-scope `static` are read off
; the tree with the scope each sits in (analysis/src/extract/cpp_scopes.cpp).

; Internal linkage: what an anonymous namespace defines is seen by this file alone.
(namespace_definition !name body: (declaration_list) @scope.file)
; `extern "C"`: one name for the linker, whatever namespace or language it is written in.
((linkage_specification value: (string_literal (string_content) @_c)) @scope.global
  (#eq? @_c "C"))

; GoogleTest: TEST(Suite, Name) parses as a function definition named TEST.
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#any-of? @_m "TEST" "TEST_F" "TEST_P")
    parameters: (parameter_list) @name)) @test
; What the head names parses as parameter types. A fixture is one, a suite's
; and a test's name is not.
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#eq? @_m "TEST")
    parameters: (parameter_list) @reference.skip))
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#any-of? @_m "TEST_F" "TEST_P" "TYPED_TEST" "TYPED_TEST_P")
    parameters: (parameter_list . (parameter_declaration) . (parameter_declaration) @reference.skip)))

; Environment variables: getenv("X"), std::getenv("X").
(call_expression
  function: [(identifier) (qualified_identifier)] @_g
    (#any-of? @_g "getenv" "std::getenv" "secure_getenv")
  arguments: (argument_list . (string_literal) @literal.env_var))
