; From tree-sitter/tree-sitter-cpp (MIT, grammar-cpp in third_party/manifest.json): cpp/queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: a union is defined where its body is; `union value v;` uses one.

(struct_specifier name: (type_identifier) @name body:(_)) @definition.class

(union_specifier name: (type_identifier) @name body:(_)) @definition.class

(function_declarator declarator: (identifier) @name) @definition.function

(function_declarator declarator: (field_identifier) @name) @definition.function

(function_declarator declarator: (qualified_identifier scope: (namespace_identifier) @local.scope name: (identifier) @name)) @definition.method

(type_definition declarator: (type_identifier) @name) @definition.type

(enum_specifier name: (type_identifier) @name) @definition.type

(class_specifier name: (type_identifier) @name) @definition.class
