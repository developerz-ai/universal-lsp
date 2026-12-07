; Extraction facts for Java, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(constructor_declaration name: (identifier) @name) @definition.method
(enum_declaration name: (identifier) @name) @definition.class
(field_declaration declarator: (variable_declarator name: (identifier) @name)) @definition.field
(import_declaration (scoped_identifier) @import.source) @import
(import_declaration (scoped_identifier name: (identifier) @import.name)) @import
(marker_annotation name: (identifier) @name) @reference.decorate
(annotation name: (identifier) @name) @reference.decorate
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type

; JUnit.
(method_declaration
  (modifiers (marker_annotation name: (identifier) @_a (#eq? @_a "Test")))
  name: (identifier) @name) @test
