; Extraction facts for Go, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(method_declaration
  receiver: (parameter_list
    (parameter_declaration
      type: [(type_identifier) @qualifier (pointer_type (type_identifier) @qualifier)]))
  name: (field_identifier) @name) @definition.method
(source_file (const_declaration (const_spec name: (identifier) @name) @definition.constant))
(source_file (var_declaration (var_spec name: (identifier) @name) @definition.variable))
(field_declaration name: (field_identifier) @name) @definition.field
(import_spec path: (_) @import.source) @import
(import_spec name: (_) @import.name path: (_) @import.source) @import
(composite_literal type: (type_identifier) @name) @reference.instantiate
(assignment_statement left: (expression_list (identifier) @name)) @reference.write

; go test: TestX, BenchmarkX, FuzzX, ExampleX.
((function_declaration name: (identifier) @name) @test
  (#match? @name "^(Test|Benchmark|Fuzz|Example)"))
