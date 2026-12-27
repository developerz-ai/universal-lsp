; From tree-sitter/tree-sitter-scala (MIT, grammar-scala in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Adapted to the engine's vocabulary: an `object` is a class with one instance, an enum
; case a member of it, a class parameter a field. Members of a template body are
; methods and fields; val/var/def inside a block are locals and are left out.
; Abstract `def`s, method calls, `given`s and Scala 3 extension methods are added.

; Definitions

(package_clause
  name: (package_identifier) @name) @definition.module

(trait_definition
  name: (identifier) @name) @definition.interface

(enum_definition
  name: (identifier) @name) @definition.enum

(simple_enum_case
  name: (identifier) @name) @definition.enum_member

(full_enum_case
  name: (identifier) @name) @definition.enum_member

(class_definition
  name: (identifier) @name) @definition.class

(object_definition
  name: (identifier) @name) @definition.class

(type_definition
  name: (type_identifier) @name) @definition.type

(class_parameter
  name: (identifier) @name) @definition.field

(compilation_unit
  [
    (function_definition name: [(identifier) (operator_identifier)] @name)
    (function_declaration name: [(identifier) (operator_identifier)] @name)
  ] @definition.function)

(template_body
  [
    (function_definition name: [(identifier) (operator_identifier)] @name)
    (function_declaration name: [(identifier) (operator_identifier)] @name)
  ] @definition.method)

; Scala 3 `extension (s: Store) def shout()`: a function, called on a Store.
(extension_definition
  body: [
    (function_definition name: [(identifier) (operator_identifier)] @name)
    (function_declaration name: [(identifier) (operator_identifier)] @name)
  ] @definition.function)

(compilation_unit
  [
    (val_definition pattern: (identifier) @name)
    (var_definition pattern: (identifier) @name)
    (given_definition name: (identifier) @name)
  ] @definition.variable)

(template_body
  [
    (val_definition pattern: (identifier) @name)
    (var_definition pattern: (identifier) @name)
    (val_declaration name: (identifier) @name)
    (var_declaration name: (identifier) @name)
    (given_definition name: (identifier) @name)
  ] @definition.field)

; References

(call_expression
  function: (identifier) @name) @reference.call

(call_expression
  function: (field_expression field: (identifier) @name)) @reference.call

(instance_expression
  (type_identifier) @name) @reference.instantiate

(instance_expression
  (generic_type
    (type_identifier) @name)) @reference.instantiate

(extends_clause
  (type_identifier) @name) @reference.inherit

(extends_clause
  (generic_type
    (type_identifier) @name)) @reference.inherit
