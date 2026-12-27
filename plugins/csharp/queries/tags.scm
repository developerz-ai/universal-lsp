; From tree-sitter/tree-sitter-c-sharp (MIT, grammar-csharp in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Adapted: base lists are @reference.inherit, the bare @module pattern is gone,
; qualified namespace names are captured whole; structs, enums, records,
; properties, constructors, fields and plain calls are added.

(namespace_declaration name: (_) @name) @definition.module
(file_scoped_namespace_declaration name: (_) @name) @definition.module.section

(class_declaration name: (identifier) @name) @definition.class
(record_declaration name: (identifier) @name) @definition.class
(record_declaration "struct" name: (identifier) @name) @definition.struct
(struct_declaration name: (identifier) @name) @definition.struct
(enum_declaration name: (identifier) @name) @definition.enum
(enum_member_declaration name: (identifier) @name) @definition.enum_member
(interface_declaration name: (identifier) @name) @definition.interface
(delegate_declaration name: (identifier) @name) @definition.type

(method_declaration name: (identifier) @name) @definition.method
(constructor_declaration name: (identifier) @name) @definition.method
; `public T this[long id]` and `operator +`: named by the keyword and the operator. A
; destructor is `~Till`, a conversion `operator bool` (extract/implicit_names.hpp).
(indexer_declaration "this" @name @definition.implicit) @definition.method
(operator_declaration operator: _ @name @definition.implicit) @definition.method
(destructor_declaration name: (identifier) @name) @definition.method
(conversion_operator_declaration type: (_) @name) @definition.method
(property_declaration name: (identifier) @name) @definition.field
(field_declaration
  (variable_declaration
    (variable_declarator name: (identifier) @name))) @definition.field
; `const int Limit = 8;`, `static readonly Item Empty = ...;`: one value, the type's.
((field_declaration
  (modifier) @_const
  (variable_declaration
    (variable_declarator name: (identifier) @name))) @definition.constant
  (#eq? @_const "const"))
((field_declaration
  (modifier) @_static
  (modifier) @_readonly
  (variable_declaration
    (variable_declarator name: (identifier) @name))) @definition.constant
  (#eq? @_static "static") (#eq? @_readonly "readonly"))
((field_declaration
  (modifier) @_readonly
  (modifier) @_static
  (variable_declaration
    (variable_declarator name: (identifier) @name))) @definition.constant
  (#eq? @_static "static") (#eq? @_readonly "readonly"))

(class_declaration (base_list (identifier) @name)) @reference.inherit
(struct_declaration (base_list (identifier) @name)) @reference.inherit
(record_declaration (base_list (identifier) @name)) @reference.inherit
(interface_declaration (base_list (identifier) @name)) @reference.inherit

(object_creation_expression type: (identifier) @name) @reference.instantiate
(object_creation_expression type: (generic_name (identifier) @name)) @reference.instantiate

(type_parameter_constraints_clause (identifier) @name) @reference.type

(type_parameter_constraint (type type: (identifier) @name)) @reference.type

(variable_declaration type: (identifier) @name) @reference.type

(invocation_expression function: (member_access_expression name: (identifier) @name)) @reference.call
(invocation_expression function: (identifier) @name) @reference.call
(invocation_expression function: (generic_name (identifier) @name)) @reference.call
(invocation_expression
  function: (member_access_expression name: (generic_name (identifier) @name))) @reference.call

; Parameter, return and property types (`UserRepo repo`), attributes, writes.
(parameter type: (identifier) @name) @reference.type
(method_declaration returns: (identifier) @name) @reference.type
(property_declaration type: (identifier) @name) @reference.type
(generic_name (identifier) @name) @reference.type
(type_argument_list (identifier) @name) @reference.type
(attribute name: (identifier) @name) @reference.decorate
; A nested initializer (`Customer = { Name = x }`) is no write (facts.scm).
(assignment_expression
  left: (identifier) @name
  right: (_) @_value (#not-match? @_value "^[{]")) @reference.write
(assignment_expression
  left: (member_access_expression expression: "this" name: (identifier) @name)) @reference.write
