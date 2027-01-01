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
; `EACH(x, xs) {` in a function: a macro's (tags.scm).
(compound_statement (function_definition !type
  declarator: (function_declarator declarator: (identifier) @name)) @reference.call)
; `NO_COPY(Store);` in a class, read as a function without a return type. Where it is one, a
; constructor, its name is no use (cpp_macro_use, analysis/src/extract/cpp_macro_use.cpp).
(declaration !type
  declarator: (function_declarator declarator: (identifier) @name)) @reference.call
; `int (next)(state* s);`: a function too (plugins/c/queries/facts.scm).
(function_declarator
  declarator: (parenthesized_declarator (identifier) @name)) @definition.function
(preproc_include path: (_) @import.source) @import
; An `#include` in a list (plugins/c/queries/facts.scm).
((ERROR "#include") @import . (string_literal) @import.source)
(type_identifier) @name @reference.type
; `Store` of `Store::open()`, `Store::kMax` and `int Store::size() {`: the class, the enum
; or the alias a path leads through. Of a namespace it is no use, which the resolver tells.
((qualified_identifier scope: (namespace_identifier) @name @reference.type)
  (#not-eq? @name "std"))
; Every other name of an expression: a macro, an enumerator, a variable, a function that
; is a value (`&f`, a table of callbacks). What declares a name, and what a parameter or
; a local variable is, the scope walk leaves out (analysis/src/extract/cpp_scopes.cpp);
; it also reads the bodies of macros and the names an `#if` asks about.
(identifier) @name @reference.read
((template_function name: (identifier) @reference.skip)
  (#any-of? @reference.skip "static_cast" "dynamic_cast" "const_cast" "reinterpret_cast"))
(field_expression field: (field_identifier) @name) @reference.read
(offsetof_expression member: (field_identifier) @name) @reference.read
(assignment_expression left: (identifier) @name) @reference.write
(assignment_expression left: (field_expression field: (field_identifier) @name)) @reference.write
(update_expression argument: [
  (identifier) @name
  (field_expression field: (field_identifier) @name)]) @reference.write
; `{.port = 80}`: whose `port`, the walk finds in what is initialized. With `designator:` in
; front a match has the first of `.a.b` alone: a field said again is seen once.
(initializer_pair (field_designator (field_identifier) @name) @reference.write)
; No uses: a macro's parameters, the names of attributes and of `asm` operands.
(preproc_params) @reference.skip
(attribute_specifier (argument_list [
  (identifier) @reference.skip
  (call_expression function: (identifier) @reference.skip)]))
(gnu_asm_output_operand symbol: (identifier) @reference.skip)
(gnu_asm_input_operand symbol: (identifier) @reference.skip)
(assignment_expression left: (qualified_identifier name: (identifier) @name)) @reference.write
; `Box() : size_(0)`, and `int Box::count = 0;` outside the class. `Box() : Shape(1)` and
; `Pile<int>(1)` look like a field's: that it is a base, the resolver tells. A path is a type's.
(field_initializer (field_identifier) @name) @reference.write
(field_initializer (template_method name: (field_identifier) @name)) @reference.write
(field_initializer (qualified_identifier name: [
  (field_identifier) @name
  (template_method name: (field_identifier) @name)
  (qualified_identifier name: [
    (field_identifier) @name
    (template_method name: (field_identifier) @name)])])) @reference.call
(declaration declarator: (qualified_identifier name: (identifier) @name)) @reference.write
(declaration declarator: (init_declarator
  declarator: (qualified_identifier name: (identifier) @name))) @reference.write
(destructor_name) @reference.skip
(attribute_declaration) @reference.skip

; Macros, members, variables outside functions, and the typedefs whose name is inside a
; declarator: as in C, and references.
; A comment in a macro's text that goes on behind it: the parser gives up on the head,
; and takes a word behind the comment for the name.
(preproc_def . name: (identifier) @name) @definition.macro
(preproc_function_def . name: (identifier) @name) @definition.macro
(preproc_def . (ERROR . (identifier) @name . (preproc_params))) @definition.macro
(preproc_function_def . (ERROR . (identifier) @name . (preproc_params))) @definition.macro
(type_definition
  declarator: [(pointer_declarator) (array_declarator) (function_declarator) (reference_declarator)] @name.declarator) @definition.type
(field_declaration declarator: (_) @name.declarator) @definition.field
((declaration
  (type_qualifier) @_const (#any-of? @_const "const" "constexpr")
  declarator: [
    (identifier) @name
    (array_declarator declarator: (identifier) @name)
    (init_declarator
      declarator: [
        (identifier) @name
        (array_declarator declarator: (identifier) @name)])]) @definition.constant
  (#not-has-ancestor? @definition.constant function_definition lambda_expression compound_statement))
; `char* const p`, `char* const names[]`: here it is `p` that is constant.
((declaration
  declarator: [
    (pointer_declarator
      (type_qualifier) @_const
      declarator: [
        (identifier) @name
        (array_declarator declarator: (identifier) @name)])
    (init_declarator
      declarator: (pointer_declarator
        (type_qualifier) @_const
        declarator: [
          (identifier) @name
          (array_declarator declarator: (identifier) @name)]))]) @definition.constant
  (#eq? @_const "const")
  (#not-has-ancestor? @definition.constant function_definition lambda_expression compound_statement))
; `constexpr const char* name = "x";` is one whatever it points to.
((declaration
  (type_qualifier) @_const (#eq? @_const "constexpr")
  declarator: (init_declarator
    declarator: (pointer_declarator declarator: (identifier) @name))) @definition.constant
  (#not-has-ancestor? @definition.constant function_definition lambda_expression compound_statement))
((declaration declarator: (_) @name.declarator) @definition.variable
  (#not-has-ancestor? @definition.variable function_definition lambda_expression compound_statement))

; In an `#if`, where a statement may stand too, the grammar reads `Box *(*open)(Box *from);` as a
; product that nobody uses. It declares a pointer to a function, and `Box` is a type.
((expression_statement (binary_expression
  left: (identifier)
  operator: "*"
  right: (call_expression function: (parenthesized_expression
    (pointer_expression operator: "*" argument: (identifier) @name))))) @definition.variable
  (#not-has-ancestor? @definition.variable function_definition lambda_expression compound_statement))
((expression_statement (binary_expression
  left: (identifier) @name
  operator: "*"
  right: (call_expression function: (parenthesized_expression
    (pointer_expression operator: "*" argument: (identifier) @reference.skip))))) @reference.type
  (#not-has-ancestor? @reference.type function_definition lambda_expression compound_statement))
; And what stands in its parentheses are parameters: `Box *from`, `Box`.
((expression_statement (binary_expression
  left: (identifier)
  operator: "*"
  right: (call_expression
    function: (parenthesized_expression (pointer_expression operator: "*" argument: (identifier)))
    arguments: (argument_list [
      (identifier) @name
      (binary_expression
        left: (identifier) @name
        operator: ["*" "&" "&&"]
        right: [
          (identifier) @reference.skip
          (pointer_expression argument: (identifier) @reference.skip)])])))) @reference.type
  (#not-has-ancestor? @reference.type function_definition lambda_expression compound_statement))

; `Info* Suite::get() {`: its definition is the function around it, whatever it returns
; (function_of, analysis/src/extract/cpp_declarators.hpp).
(function_declarator
  declarator: (qualified_identifier scope: (_) @qualifier name: (_) @name)) @definition.method
; An operator and a destructor in their class, or a free operator: named as written, however it is
; spaced (extract/operator_names.hpp).
(function_declarator declarator: [(operator_name) (destructor_name)] @name) @definition.function
; `operator=(other.span());`, a call alone in a statement: the grammar reads a declaration of one,
; and of what is called in its arguments.
(compound_statement (ERROR (function_declarator declarator: (operator_name)) @definition.skip))
(compound_statement (ERROR (function_declarator
  declarator: (operator_name)
  parameters: (parameter_list
    (parameter_declaration declarator: (function_declarator) @definition.skip)))))
; A conversion, whose declarator is in its name: `operator const char*() const`.
([(declaration declarator: (operator_cast) @name @definition.function)
  (function_definition declarator: (operator_cast) @name @definition.function)])
([(declaration declarator: (qualified_identifier scope: (_) @qualifier name: (_) @name))
  (function_definition declarator: (qualified_identifier scope: (_) @qualifier name: (_) @name))]
  @definition.method
  (#match? @name "^([^(]*::)?operator[^A-Za-z0-9_]"))
; A specialization is a class beside the one it specializes: its arguments are
; part of its qualified name, and its head is no use of the template.
(class_specifier name: (template_type
    name: (type_identifier) @name arguments: (_) @name.arguments) body: (_)) @definition.class
(struct_specifier name: (template_type
    name: (type_identifier) @name arguments: (_) @name.arguments) body: (_)) @definition.struct
(class_specifier name: (qualified_identifier scope: (_) @qualifier
    name: (template_type name: (type_identifier) @name arguments: (_) @name.arguments))
  body: (_)) @definition.class
(struct_specifier name: (qualified_identifier scope: (_) @qualifier
    name: (template_type name: (type_identifier) @name arguments: (_) @name.arguments))
  body: (_)) @definition.struct
; `struct Job::State {`: written out outside the class that declares it.
(class_specifier name: (qualified_identifier scope: (_) @qualifier
    name: [(type_identifier) (qualified_identifier name: (type_identifier))] @name)
  body: (_)) @definition.class
([(struct_specifier name: (qualified_identifier scope: (_) @qualifier
    name: [(type_identifier) (qualified_identifier name: (type_identifier))] @name) body: (_))
  (union_specifier name: (qualified_identifier scope: (_) @qualifier
    name: [(type_identifier) (qualified_identifier name: (type_identifier))] @name) body: (_))
  ] @definition.struct)
(enum_specifier name: (qualified_identifier scope: (_) @qualifier
    name: [(type_identifier) (qualified_identifier name: (type_identifier))] @name)
  body: (_)) @definition.enum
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
(enumerator name: (identifier) @name) @definition.enum_member
; `using Id = unsigned long;`, `template <typename T> using Pile = Stack<T, 8>;`
; and concepts, which say what a type must offer.
(alias_declaration name: (type_identifier) @name) @definition.type
(concept_definition name: (identifier) @name) @definition.interface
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

; GoogleTest: TEST(Suite, Name) parses as a function definition named TEST. It is the test
; `Suite.Name`, as the runner calls it.
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#eq? @_m "TEST")
    parameters: (parameter_list
      . (parameter_declaration) @test.title . (parameter_declaration) @test.title .))) @test
; Of these the body is a member function of a class derived from the fixture, `Suite`.
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#any-of? @_m "TEST_F" "TEST_P" "TYPED_TEST" "TYPED_TEST_P")
    parameters: (parameter_list
      . (parameter_declaration) @test.title @test.fixture
      . (parameter_declaration) @test.title .))) @test
; Boost.Test: `BOOST_FIXTURE_TEST_CASE(Opens, Till)`. A `BOOST_AUTO_TEST_CASE` may stand in a suite
; that has a fixture, which nothing here says: what its body names is not explained.
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#eq? @_m "BOOST_FIXTURE_TEST_CASE")
    parameters: (parameter_list
      . (parameter_declaration) @test.title . (parameter_declaration) @test.fixture))) @test
; Catch2, doctest: named by the first text in the brackets, which the tree does not have.
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#any-of? @_m "TEST_CASE" "TEST_CASE_TEMPLATE" "TEMPLATE_TEST_CASE" "SCENARIO")
    parameters: (parameter_list) @test.title)) @test
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#any-of? @_m "TEST_CASE_FIXTURE" "TEST_CASE_METHOD" "SCENARIO_METHOD")
    parameters: (parameter_list . (parameter_declaration) @test.fixture) @test.title)) @test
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

; The system starts a program, or a library of Windows, by these names; in a namespace they are any,
; and a method has a `field_identifier`.
((function_declarator declarator: (identifier) @definition.implicit)
  (#any-of? @definition.implicit "main" "wmain" "WinMain" "wWinMain" "DllMain")
  (#not-has-ancestor? @definition.implicit namespace_definition))
