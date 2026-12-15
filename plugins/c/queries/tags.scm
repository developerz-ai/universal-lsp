; From tree-sitter/tree-sitter-c (MIT, grammar-c in third_party/manifest.json): c/queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: a union or an enum is defined where its body is; `union value v;` and
; `enum color c;` use one.

(struct_specifier name: (type_identifier) @name body:(_)) @definition.class

(union_specifier name: (type_identifier) @name body:(_)) @definition.class

(function_declarator declarator: (identifier) @name) @definition.function

(type_definition declarator: (type_identifier) @name) @definition.type

(enum_specifier name: (type_identifier) @name body:(_)) @definition.type
