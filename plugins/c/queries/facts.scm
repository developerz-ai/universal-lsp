; Extraction facts for C, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(call_expression function: (identifier) @name) @reference.call
(call_expression function: (field_expression field: (field_identifier) @name)) @reference.call
; `dispatch (OP(i)) {`: a call, a macro's as a rule (tags.scm).
(function_definition declarator: (parenthesized_declarator
  (function_declarator declarator: (identifier) @name))) @reference.call
(preproc_include path: (_) @import.source) @import
; `struct cmd table[] = {` above `#include "commands.def"`: the grammar has no such line in a list.
((ERROR "#include") @import . (string_literal) @import.source)
(type_identifier) @name @reference.type
; Every other name of an expression: a macro, an enumerator, a variable, a function that
; is a value (`&f`, a table of callbacks). What declares a name, and what a parameter or
; a local variable is, the scope walk leaves out (analysis/src/extract/cpp_scopes.cpp);
; it also reads the bodies of macros and the names an `#if` asks about.
(identifier) @name @reference.read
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

; `LUA_API int (lua_next) (lua_State *L);`: a function too, out of reach of a macro of its
; name. `int (*hook)(int);` has a pointer between them, and is a variable.
(function_declarator
  declarator: (parenthesized_declarator (identifier) @name)) @definition.function

; Macros, enumerators and the typedefs whose name is inside a declarator:
; `typedef int (*compare_fn)(int);`, `typedef void handler_t(int);`,
; `typedef struct node *node_ptr;`, `typedef int vec3[3];`.
; A comment in a macro's text that goes on behind it: the parser gives up on the head,
; and takes a word behind the comment for the name.
(preproc_def . name: (identifier) @name) @definition.macro
(preproc_function_def . name: (identifier) @name) @definition.macro
(preproc_def . (ERROR . (identifier) @name . (preproc_params))) @definition.macro
(preproc_function_def . (ERROR . (identifier) @name . (preproc_params))) @definition.macro
(enumerator name: (identifier) @name) @definition.enum_member
(type_definition
  declarator: [(pointer_declarator) (array_declarator) (function_declarator)] @name.declarator) @definition.type

; Members: `double x, y;`, `struct point *next;`, `char name[32];`,
; `double (*area)(const struct shape *self);`.
(field_declaration declarator: (_) @name.declarator) @definition.field

; File-level variables, declared (`extern int count;`) or defined, under any nesting of
; conditionals and `extern "C" { }`; a `const` one is a constant, and one whose `const`
; is for what it points to is not. One in
; a function is a local, also under a conditional of its own (and K&R parameter
; declarations are none). The walk finds which are `static`: this file's alone, as functions.
((declaration
  (type_qualifier) @_const (#any-of? @_const "const" "constexpr")
  declarator: [
    (identifier) @name
    (array_declarator declarator: (identifier) @name)
    (init_declarator
      declarator: [
        (identifier) @name
        (array_declarator declarator: (identifier) @name)])]) @definition.constant
  (#not-has-ancestor? @definition.constant function_definition compound_statement))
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
  (#not-has-ancestor? @definition.constant function_definition compound_statement))
; `constexpr const char* name = "x";` is one whatever it points to.
((declaration
  (type_qualifier) @_const (#eq? @_const "constexpr")
  declarator: (init_declarator
    declarator: (pointer_declarator declarator: (identifier) @name))) @definition.constant
  (#not-has-ancestor? @definition.constant function_definition compound_statement))
((declaration declarator: (_) @name.declarator) @definition.variable
  (#not-has-ancestor? @definition.variable function_definition compound_statement))

; In an `#if`, where a statement may stand too, the grammar reads `Box *(*open)(Box *from);` as a
; product that nobody uses. It declares a pointer to a function, and `Box` is a type.
((expression_statement (binary_expression
  left: (identifier)
  operator: "*"
  right: (call_expression function: (parenthesized_expression
    (pointer_expression operator: "*" argument: (identifier) @name))))) @definition.variable
  (#not-has-ancestor? @definition.variable function_definition compound_statement))
((expression_statement (binary_expression
  left: (identifier) @name
  operator: "*"
  right: (call_expression function: (parenthesized_expression
    (pointer_expression operator: "*" argument: (identifier) @reference.skip))))) @reference.type
  (#not-has-ancestor? @reference.type function_definition compound_statement))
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
        operator: "*"
        right: [
          (identifier) @reference.skip
          (pointer_expression argument: (identifier) @reference.skip)])])))) @reference.type
  (#not-has-ancestor? @reference.type function_definition compound_statement))

; Environment variables: getenv("X"). No test pattern: a test_ prefix alone
; also names production functions (test_and_set).
(call_expression
  function: (identifier) @_g (#any-of? @_g "getenv" "secure_getenv")
  arguments: (argument_list . (string_literal) @literal.env_var))

; `API status create(handle** out);` with an unexpanded `API` can parse as the
; variable `API status`, a missing `;` and the call `create(handle * *out)`.
; Nothing is called at file level: it is the prototype.
([
  (translation_unit
    (declaration (MISSING ";")) .
    (expression_statement (call_expression function: (identifier) @name)) @definition.function)
  (declaration_list
    (declaration (MISSING ";")) .
    (expression_statement (call_expression function: (identifier) @name)) @definition.function)
])

; The system starts a program by this name.
((function_declarator declarator: (identifier) @definition.implicit)
  (#eq? @definition.implicit "main"))
