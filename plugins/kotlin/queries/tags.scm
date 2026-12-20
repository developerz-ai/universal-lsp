; Authored here: fwcd/tree-sitter-kotlin ships no tags.scm.
; A `class_declaration` is a class, an interface or an enum class by its
; keyword. Functions and properties declared inside another function are left
; out: they are locals.

(class_declaration "class" (type_identifier) @name) @definition.class
(class_declaration "interface" (type_identifier) @name) @definition.interface
(object_declaration (type_identifier) @name) @definition.module
(type_alias (type_identifier) @name) @definition.type
(enum_entry (simple_identifier) @name) @definition.constant

(source_file (function_declaration (simple_identifier) @name) @definition.function)
(class_body (function_declaration (simple_identifier) @name) @definition.method)
(secondary_constructor "constructor" @name) @definition.method
(enum_class_body (function_declaration (simple_identifier) @name) @definition.method)

(source_file
  (property_declaration
    (variable_declaration (simple_identifier) @name)) @definition.variable)
(class_body
  (property_declaration
    (variable_declaration (simple_identifier) @name)) @definition.field)
(enum_class_body
  (property_declaration
    (variable_declaration (simple_identifier) @name)) @definition.field)
(class_parameter
  (binding_pattern_kind)
  (simple_identifier) @name) @definition.field

(delegation_specifier (user_type (type_identifier) @name)) @reference.inherit
(delegation_specifier
  (constructor_invocation (user_type (type_identifier) @name))) @reference.inherit
; class Cached(repo: Repo) : Repo by repo
(delegation_specifier
  (explicit_delegation . (user_type (type_identifier) @name))) @reference.inherit

; Order("ada") constructs and f() calls read the same; both are calls.
(call_expression (simple_identifier) @name) @reference.call
(call_expression
  (navigation_expression
    (navigation_suffix (simple_identifier) @name) .)) @reference.call

; Types in annotations (`order: Order`), annotations, and plain writes.
; A qualified type (`a.b.Shape`) is a reference to its last name only.
(user_type (type_identifier) @name .) @reference.type
(user_type (type_identifier) @name . (type_arguments)) @reference.type
(annotation (user_type (type_identifier) @name)) @reference.decorate
(annotation
  (constructor_invocation (user_type (type_identifier) @name))) @reference.decorate
; Only the assigned name is written: `status = x`, `this.status = x`. In
; `other.status = x`, `other` is read. In a property's accessor `field` is the
; property's own storage, not a name; anywhere else it is a name like another.
((assignment
  (directly_assignable_expression . (simple_identifier) @name .)) @reference.write
  (#not-eq? @name "field"))
; `count = 2` with a parameter or local `count` around it writes that, not an outer `count`.
(assignment (directly_assignable_expression . (simple_identifier) @reference.local .))
((assignment
  (directly_assignable_expression . (simple_identifier) @name .)) @reference.write
  (#eq? @name "field")
  (#not-has-ancestor? @name getter setter))
(assignment
  (directly_assignable_expression
    (navigation_suffix (simple_identifier) @name) .)) @reference.write

; `::handle`, `Circle::area` name a function without calling it.
(callable_reference "::" . (simple_identifier) @name) @reference.read
