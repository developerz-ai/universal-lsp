; From tree-sitter/tree-sitter-cpp (MIT, grammar-cpp in third_party/manifest.json): cpp/queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: a union or an enum is defined where its body is, or an enum where its type
; is said (`enum class E : int;`); `union value v;` uses one. A union is a struct, an
; enum an enum, a function in a class body a method (one with no return type, a
; constructor, is made one by extract/collector_defs.cpp).

(struct_specifier name: (type_identifier) @name body:(_)) @definition.struct

(union_specifier name: (type_identifier) @name body:(_)) @definition.struct

; `else if (x) {` behind a directive and `sizeof(T) > n` in a macro's arguments read as
; functions of that name. `EACH(x, xs) {`, a macro before a block, reads as one with no
; type: in a function there is none, but for the constructors of its classes.
((function_declarator declarator: (identifier) @name) @definition.function
  (#not-has-parent? @definition.function function_definition)
  (#not-any-of? @name "if" "for" "while" "switch" "return" "sizeof"))
((function_definition type: (_)
  declarator: (function_declarator declarator: (identifier) @name) @definition.function)
  (#not-any-of? @name "if" "for" "while" "switch" "return" "sizeof"))
((function_definition !type
  declarator: (function_declarator declarator: (identifier) @name) @definition.function)
  (#not-has-ancestor? @definition.function compound_statement))
(field_declaration_list (function_definition !type
  declarator: (function_declarator declarator: (identifier) @name) @definition.function))

(function_declarator declarator: (field_identifier) @name) @definition.method

(function_declarator declarator: (qualified_identifier scope: (namespace_identifier) @local.scope name: (identifier) @name)) @definition.method

; A `typedef` that writes a body out: plugins/c/queries/tags.scm.
(type_definition
  type: [
    (primitive_type) (sized_type_specifier) (type_identifier) (template_type)
    (qualified_identifier) (dependent_type) (decltype)
    (class_specifier !body) (struct_specifier !body) (union_specifier !body)
    (enum_specifier !body)]
  declarator: (type_identifier) @name) @definition.type
((type_definition
  type: [
    (class_specifier name: (type_identifier) @_tag body: (_))
    (struct_specifier name: (type_identifier) @_tag body: (_))
    (union_specifier name: (type_identifier) @_tag body: (_))
    (enum_specifier name: (type_identifier) @_tag body: (_))]
  declarator: (type_identifier) @name) @definition.type
  (#not-eq? @name @_tag))
((type_definition
  type: [
    (class_specifier name: (type_identifier) @_tag body: (_))
    (struct_specifier name: (type_identifier) @_tag body: (_))
    (union_specifier name: (type_identifier) @_tag body: (_))
    (enum_specifier name: (type_identifier) @_tag body: (_))]
  declarator: (type_identifier) @reference.skip)
  (#eq? @reference.skip @_tag))
(type_definition
  type: [(struct_specifier !name body: (_)) (union_specifier !name body: (_))]
  declarator: (type_identifier) @name) @definition.struct
(type_definition
  type: (enum_specifier !name body: (_))
  declarator: (type_identifier) @name) @definition.enum

(enum_specifier name: (type_identifier) @name body: (_)) @definition.enum
(enum_specifier name: (type_identifier) @name base: (_) !body) @definition.enum

(class_specifier name: (type_identifier) @name) @definition.class
