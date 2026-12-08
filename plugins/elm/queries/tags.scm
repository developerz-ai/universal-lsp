; From elm-tooling/tree-sitter-elm (MIT, grammar-elm in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Adapted to the engine's vocabulary: a declaration without parameters is a
; constant, union variants are constants, ports and record fields are
; definitions, a qualified name is its last segment. Dropped: a type
; annotation's own name and the exposing list as references.

(module_declaration
  name: (upper_case_qid) @name) @definition.module

(value_declaration
  (function_declaration_left
    (lower_case_identifier) @name
    pattern: (_))) @definition.function

(value_declaration
  (function_declaration_left
    .
    (lower_case_identifier) @name
    .)) @definition.constant

(port_annotation
  name: (lower_case_identifier) @name) @definition.function

(type_declaration
  name: (upper_case_identifier) @name) @definition.type

(type_alias_declaration
  name: (upper_case_identifier) @name) @definition.type

(type_alias_declaration
  typeExpression: (type_expression
    part: (record_type
      fieldType: (field_type
        name: (lower_case_identifier) @name) @definition.field)))

(type_declaration
  unionVariant: (union_variant
    name: (upper_case_identifier) @name) @definition.constant)

(function_call_expr
  target: (value_expr
    name: (value_qid
      (lower_case_identifier) @name))) @reference.call

(type_ref
  (upper_case_qid
    (upper_case_identifier) @name .)) @reference.type

(value_expr
  (upper_case_qid
    (upper_case_identifier) @name .)) @reference.read
