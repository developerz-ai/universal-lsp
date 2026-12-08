; From tree-sitter/tree-sitter-c (MIT, grammar-c in third_party/manifest.json): c/queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

(struct_specifier name: (type_identifier) @name body:(_)) @definition.class

(declaration type: (union_specifier name: (type_identifier) @name)) @definition.class

(function_declarator declarator: (identifier) @name) @definition.function

(type_definition declarator: (type_identifier) @name) @definition.type

(enum_specifier name: (type_identifier) @name) @definition.type
