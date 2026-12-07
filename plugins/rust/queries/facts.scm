; Extraction facts for Rust, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(mod_item body: (declaration_list (function_item name: (identifier) @name) @definition.function))
(impl_item
  type: [(type_identifier) @qualifier (generic_type type: (type_identifier) @qualifier)]
  body: (declaration_list (function_item name: (identifier) @name) @definition.method))
(const_item name: (identifier) @name) @definition.constant
(static_item name: (identifier) @name) @definition.constant
(field_declaration name: (field_identifier) @name) @definition.field
(use_declaration argument: (_) @import.source) @import
(use_declaration argument: (identifier) @import.name) @import
(use_declaration argument: (scoped_identifier name: (identifier) @import.name)) @import
(use_declaration argument: (use_as_clause alias: (identifier) @import.name)) @import
(use_declaration argument: (scoped_use_list list: (use_list (identifier) @import.name))) @import
(use_declaration
  argument: (scoped_use_list list: (use_list (scoped_identifier name: (identifier) @import.name)))) @import
(call_expression function: (scoped_identifier name: (identifier) @name)) @reference.call
(struct_expression name: (type_identifier) @name) @reference.instantiate
(attribute_item (attribute (identifier) @name)) @reference.decorate
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type

; #[test] fn x() and the conventional `mod tests`.
((attribute_item (attribute (identifier) @_t (#eq? @_t "test")))
  .
  (function_item name: (identifier) @name) @test)
((mod_item name: (identifier) @name) @test.suite (#eq? @name "tests"))
