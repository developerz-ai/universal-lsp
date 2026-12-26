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

; `data Color = Red | Green Int`: an enum, as plugins/ocaml has a variant. Of one
; constructor with fields, `data P = P { x :: Int }`, a record. The bar tells them
; apart: a comment may stand between two constructors.
(data_type
  name: (name) @name
  constructors: (data_constructors . (_) "|")) @definition.enum

(data_constructors
  . (data_constructor constructor: (_ name: (constructor) @name)) @definition.enum_member
  "|")
; The bar is captured so that each one is tried, not the first alone.
(data_constructors
  "|" @_bar
  . (data_constructor constructor: (_ name: (constructor) @name)) @definition.enum_member)

(data_type
  name: (name) @name
  constructors: (data_constructors . (data_constructor constructor: (record)) .)) @definition.struct

(newtype
  name: (name) @name) @definition.type

(type_synonym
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

; An operator: `a <+> b = ...` and `(<+>) a b = ...`. No use of one is read (facts.scm).
([(declarations (function (infix operator: (operator) @name)) @definition.function)
  (declarations (function name: (prefix_id (operator) @name)) @definition.function)
  (declarations (bind name: (prefix_id (operator) @name)) @definition.function)
  (class_declarations (signature name: (prefix_id (operator) @name)) @definition.method)
  (instance_declarations (function (infix operator: (operator) @name)) @definition.method)
  (instance_declarations (function name: (prefix_id (operator) @name)) @definition.method)
  (instance_declarations (bind name: (prefix_id (operator) @name)) @definition.method)])

; Applications: f x and M.f x.
(apply
  function: (variable) @name) @reference.call

(apply
  function: (qualified
    id: (variable) @name)) @reference.call

(name) @name @reference.type

; A constructor in an expression or a pattern; where it is declared is no use.
(constructor) @name @reference.read
(data_constructor constructor: (_ name: (constructor) @reference.skip))
(newtype_constructor name: (constructor) @reference.skip)
(gadt_constructor name: (constructor) @reference.skip)
