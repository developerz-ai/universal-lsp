; From tree-sitter/tree-sitter-c (MIT, grammar-c in third_party/manifest.json): c/queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: a union or an enum is defined where its body is; `union value v;` and
; `enum color c;` use one. A union is a struct, an enum an enum, and a `typedef` that
; writes the body out is told from the thing it names (below).

(struct_specifier name: (type_identifier) @name body:(_)) @definition.struct

(union_specifier name: (type_identifier) @name body:(_)) @definition.struct

; `else if (x) {` behind a directive and `sizeof(T) > n` in a macro's arguments read as
; functions of that name; `dispatch (OP(i)) {`, a macro before a block, as one called OP.
((function_declarator declarator: (identifier) @name) @definition.function
  (#not-any-of? @name "if" "for" "while" "switch" "return" "sizeof")
  (#not-has-parent? @definition.function parenthesized_declarator))

; `typedef unsigned long id_t;`, `typedef struct node node;`: another name.
(type_definition
  type: [
    (primitive_type) (sized_type_specifier) (type_identifier) (macro_type_specifier)
    (struct_specifier !body) (union_specifier !body) (enum_specifier !body)]
  declarator: (type_identifier) @name) @definition.type

; `typedef struct shape { ... } shape_t;`: `shape_t` is an alias beside `shape`.
; `typedef struct config { ... } config;`: one struct, which its tag names already.
((type_definition
  type: [
    (struct_specifier name: (type_identifier) @_tag body: (_))
    (union_specifier name: (type_identifier) @_tag body: (_))
    (enum_specifier name: (type_identifier) @_tag body: (_))]
  declarator: (type_identifier) @name) @definition.type
  (#not-eq? @name @_tag))
((type_definition
  type: [
    (struct_specifier name: (type_identifier) @_tag body: (_))
    (union_specifier name: (type_identifier) @_tag body: (_))
    (enum_specifier name: (type_identifier) @_tag body: (_))]
  declarator: (type_identifier) @reference.skip)
  (#eq? @reference.skip @_tag))

; `typedef struct { ... } pair_t;`: with no tag, the struct has the alias's name.
(type_definition
  type: [(struct_specifier !name body: (_)) (union_specifier !name body: (_))]
  declarator: (type_identifier) @name) @definition.struct
(type_definition
  type: (enum_specifier !name body: (_))
  declarator: (type_identifier) @name) @definition.enum

(enum_specifier name: (type_identifier) @name body:(_)) @definition.enum
