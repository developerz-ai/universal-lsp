; Authored here: PrestonKnopp/tree-sitter-gdscript ships no queries.
; A script is a class: `class_name` names it, and its top-level `var`s,
; `const`s, signals and `func`s are members. Variables inside a function body
; are locals and are left out.

(class_name_statement name: (name) @name) @definition.class
(class_definition name: (name) @name) @definition.class

(source (function_definition name: (name) @name) @definition.function)
(class_body (function_definition name: (name) @name) @definition.method)
(constructor_definition "_init" @name) @definition.method

(signal_statement name: (name) @name) @definition.field
(enum_definition name: (name) @name) @definition.enum
(enumerator left: (identifier) @name) @definition.enum_member

(source (const_statement name: (name) @name) @definition.constant)
(class_body (const_statement name: (name) @name) @definition.constant)
(source (variable_statement name: (name) @name) @definition.field)
(class_body (variable_statement name: (name) @name) @definition.field)

(extends_statement (type (identifier) @name)) @reference.inherit

(call . (identifier) @name) @reference.call
(attribute_call . (identifier) @name) @reference.call
