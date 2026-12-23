; From tree-sitter/tree-sitter-php (MIT, grammar-php in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Adapted: methods are @definition.method; plain `f()` and `new C` (a bare
; name) are matched; calls through a variable (`$f()`, `new $c`) are left out,
; a variable is not the callee's name; enums and constants are added. A trait is a
; class: its members are copied into the ones that use it, and no value is of its type.

(namespace_definition
  name: (namespace_name) @name
  body: (_)) @definition.module

(namespace_definition
  !body
  name: (namespace_name) @name) @definition.module.section

(interface_declaration
  name: (name) @name) @definition.interface

(trait_declaration
  name: (name) @name) @definition.class

(class_declaration
  name: (name) @name) @definition.class

(enum_declaration
  name: (name) @name) @definition.enum

(enum_case
  name: (name) @name) @definition.enum_member

(const_declaration
  (const_element . (name) @name)) @definition.constant

(class_interface_clause [(name) (qualified_name)] @name) @reference.implementation

(base_clause [(name) (qualified_name)] @name) @reference.inherit

; `use Loggable;` in a class body mixes the trait's members in.
(use_declaration [(name) (qualified_name)] @name) @reference.inherit

(property_declaration
  (property_element (variable_name (name) @name))) @definition.field

(function_definition
  name: (name) @name) @definition.function

(method_declaration
  name: (name) @name) @definition.method

(object_creation_expression
  [
    (name) @name
    (qualified_name (name) @name)
  ]) @reference.instantiate

(function_call_expression
  function: [
    (name) @name
    (qualified_name (name) @name)
  ]) @reference.call

(scoped_call_expression
  name: (name) @name) @reference.call

(member_call_expression
  name: (name) @name) @reference.call

; Declared types (`UserRepo $repo`), attributes, and variable writes. A write
; names the variable with its `$`, as a receiver spells it.
(named_type [(name) (qualified_name (name))] @name) @reference.type
(attribute [(name) (qualified_name (name))] @name) @reference.decorate
(assignment_expression left: (variable_name) @name) @reference.write
(assignment_expression
  left: (member_access_expression
    object: (variable_name (name) @_t (#eq? @_t "this"))
    name: (name) @name)) @reference.write
