; From JoranHonig/tree-sitter-solidity (MIT, grammar-solidity in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Adapted to the engine's vocabulary: library -> module; struct, enum, event
; and error -> type; base contracts are @reference.inherit; a call's @name is
; the callee identifier, not its expression wrapper; @reference.unknown on
; imports is gone (facts.scm records them). State variables, struct members,
; enum values, modifiers and `new C` are added.

;; Method and Function declarations
(contract_body
    (function_definition
        name: (identifier) @name) @definition.method)

(source_file
    (function_definition
        name: (identifier) @name) @definition.function)

(modifier_definition
  name: (identifier) @name) @definition.method

;; Contract, struct, enum and interface declarations
(contract_declaration
  name: (identifier) @name) @definition.class

(interface_declaration
  name: (identifier) @name) @definition.interface

(library_declaration
  name: (identifier) @name) @definition.module

(struct_declaration name: (identifier) @name) @definition.type
(enum_declaration name: (identifier) @name) @definition.type
(event_definition name: (identifier) @name) @definition.type
(error_declaration name: (identifier) @name) @definition.type

(struct_member name: (identifier) @name) @definition.field
(enum_value) @name @definition.constant
(state_variable_declaration name: (identifier) @name) @definition.field

;; Function calls
(call_expression
    function: (expression (identifier) @name)) @reference.call

(call_expression
    function: (expression (member_expression
        property: (identifier) @name))) @reference.call

(modifier_invocation (identifier) @name) @reference.call

(new_expression
    name: (type_name (user_defined_type (identifier) @name .))) @reference.instantiate

;; Log emit, custom error
(emit_statement name: (expression (identifier) @name)) @reference.class
(revert_statement error: (expression (identifier) @name)) @reference.class

;; Inheritance
(inheritance_specifier
    ancestor: (user_defined_type (identifier) @name . )) @reference.inherit
