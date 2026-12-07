; Authored here: tree-sitter/tree-sitter-haskell ships no tags.scm.

(header
  module: (module) @name) @definition.module

; Top level: a binding with parameters is a function (one definition per
; equation), one without is a value.
(declarations
  (function
    name: (variable) @name) @definition.function)

(declarations
  (bind
    name: (variable) @name) @definition.constant)

(data_type
  name: (name) @name) @definition.type

(newtype
  name: (name) @name) @definition.type

(type_synomym
  name: (name) @name) @definition.type

(field
  name: (field_name
    (variable) @name)) @definition.field

; Type classes, their method signatures, and instance methods.
(class
  name: (name) @name) @definition.interface

(class_declarations
  (signature
    name: (variable) @name) @definition.method)

(instance
  name: (name) @name) @reference.implementation

(instance_declarations
  [
    (function
      name: (variable) @name)
    (bind
      name: (variable) @name)
  ] @definition.method)

; Applications: f x and M.f x.
(apply
  function: (variable) @name) @reference.call

(apply
  function: (qualified
    id: (variable) @name)) @reference.call

(name) @name @reference.type
