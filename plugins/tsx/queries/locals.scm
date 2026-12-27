; From tree-sitter/tree-sitter-javascript and tree-sitter/tree-sitter-typescript
; (MIT, grammar-{javascript,typescript} in third_party/manifest.json): JavaScript's
; locals plus TypeScript's parameters. Copied so the plugin is self-contained;
; keep in step with the vendored grammar pins. Shared with plugins/tsx.
; Changed: a file's own top-level names are definitions, not locals; loops, `catch`
; and lower-case JSX tags are scopes; a `var` belongs to its function; what a rename
; must know of a use (`{ total }` is a key too).

; A block has its names from its start: `const run = () => later; const later = 1;`.
[(program) (statement_block) (switch_body)] @local.scope.whole
[
  (function_expression)
  (arrow_function)
  (function_declaration)
  (generator_function)
  (generator_function_declaration)
  (method_definition)
  (for_statement)
  (for_in_statement)
  (catch_clause)
] @local.scope
; What a `var` in them belongs to.
[
  (arrow_function) @local.scope.function ; `() => run()` has no block
  (function_expression body: (statement_block) @local.scope.function)
  (arrow_function body: (statement_block) @local.scope.function)
  (function_declaration body: (statement_block) @local.scope.function)
  (generator_function body: (statement_block) @local.scope.function)
  (generator_function_declaration body: (statement_block) @local.scope.function)
  (method_definition body: (statement_block) @local.scope.function)
  (class_static_block body: (statement_block) @local.scope.function)
  (internal_module body: (statement_block) @local.scope.function)
  (module body: (statement_block) @local.scope.function)
]

(arrow_function parameter: (identifier) @local.definition)
(catch_clause parameter: (identifier) @local.definition)
(function_expression name: (identifier) @local.definition) ; its own, for recursion
; `for (x of all)` assigns an `x` there is.
(for_in_statement kind: _ left: (identifier) @local.definition)
(for_statement initializer: (_ (variable_declarator name: (identifier) @local.definition)))
(statement_block
  (_ (variable_declarator name: (identifier) @local.definition)))
(switch_case (_ (variable_declarator name: (identifier) @local.definition)))
(switch_default (_ (variable_declarator name: (identifier) @local.definition)))
; `if (ok) { var run = pick(); }`: the whole function has `run`, not the block.
(if_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(else_clause (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(while_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(do_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(for_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(for_in_statement (variable_declaration (variable_declarator name: (identifier) @local.definition)))
(variable_declaration (variable_declarator name: (_) @local.hoisted))
(for_in_statement kind: "var" left: (_) @local.hoisted)

(export_specifier alias: (identifier) @local.definition) @local.scope
; `import { a as b }` and `export { a as b } from "x"`: `a` is the other module's.
(import_specifier name: (identifier) @local.definition alias: (_)) @local.scope
(import_specifier name: (identifier) @local.member alias: (_))
(export_specifier alias: (identifier) @local.member)
(export_specifier name: (identifier) @local.definition) @local.scope
; `export { a }` is this file's own. What has no `source` says it at the statement's start: a
; pattern that asks for one waits for it at every name of the list, each compared with all.
(export_statement !source
  (export_clause (export_specifier name: (identifier) @local.free)))

; Destructuring: `{ a, b: c, ...d }`, `[e, f = 1]`.
((shorthand_property_identifier_pattern) @local.definition
  (#set! local.rename "{old}: {new}"))
(pair_pattern value: (identifier) @local.definition)
(array_pattern (identifier) @local.definition)
(rest_pattern (identifier) @local.definition)
(assignment_pattern left: (identifier) @local.definition)
; `({ a, b: c } = all)`, `[e, f] = [f, e]` assign what there is.
((assignment_expression left: (object_pattern [
  (shorthand_property_identifier_pattern) @local.free @local.reference.write
  (object_assignment_pattern
    left: (shorthand_property_identifier_pattern) @local.free @local.reference.write)]))
  (#set! local.rename "{old}: {new}"))
(assignment_expression left: (object_pattern [
  (pair_pattern value: (identifier) @local.free @local.reference.write)
  (rest_pattern (identifier) @local.free @local.reference.write)]))
(assignment_expression left: (array_pattern [
  (identifier) @local.free @local.reference.write
  (assignment_pattern left: (identifier) @local.free @local.reference.write)
  (rest_pattern (identifier) @local.free @local.reference.write)]))
; `a` and `b` of `{ a, b: c } = all` are fields of what `all` is, whatever they bind.
(object_pattern [
  (shorthand_property_identifier_pattern) @local.field
  (object_assignment_pattern left: (shorthand_property_identifier_pattern) @local.field)
  (pair_pattern key: (property_identifier) @local.field)]) @local.field.in
(variable_declarator name: (object_pattern) @local.fields value: [
  (identifier) (this) (member_expression) (call_expression) (new_expression)] @local.fields.of)
(assignment_expression left: (object_pattern) @local.fields right: [
  (identifier) (this) (member_expression) (call_expression) (new_expression)] @local.fields.of)
(pair_pattern key: (property_identifier) @local.fields.key value: (object_pattern) @local.fields)
(variable_declarator name: (object_pattern) @local.fields
  type: (type_annotation (_) @local.fields.type))
(required_parameter pattern: (object_pattern) @local.fields
  type: (type_annotation (_) @local.fields.type))
(optional_parameter pattern: (object_pattern) @local.fields
  type: (type_annotation (_) @local.fields.type))

(identifier) @local.reference
((shorthand_property_identifier) @local.reference (#set! local.rename "{old}: {new}"))
(assignment_expression left: (identifier) @local.reference.write)
(augmented_assignment_expression left: (identifier) @local.reference.write)
(update_expression argument: (identifier) @local.reference.write)

; TypeScript: a signature's parameters are its own.
[
  (function_type)
  (constructor_type)
  (function_signature)
  (method_signature)
  (abstract_method_signature)
  (call_signature)
  (construct_signature)
] @local.scope
(required_parameter pattern: (identifier) @local.definition)
(optional_parameter pattern: (identifier) @local.definition)
; `constructor(private store: Store)`: a field of the class too.
((required_parameter [(accessibility_modifier) (override_modifier) "readonly"]
  pattern: (identifier) @local.definition) (#set! local.member))
(nested_type_identifier module: (identifier) @local.member)
(index_signature name: (identifier) @local.definition) @local.scope

; Type parameters, by themselves: `T` may be a value as well. Only an editor asks: extraction reads
; them another way (extract/type_parameters.hpp).
(type_parameter name: (type_identifier) @local.type)
(infer_type . (type_identifier) @local.type)
(mapped_type_clause name: (type_identifier) @local.type)
(type_identifier) @local.type.reference
(nested_type_identifier name: (type_identifier) @local.member) ; `Till` of `shop.Till`
(_ name: (type_identifier) @local.member type_parameters: (_)) ; what has them: `class Box<T>`
(_ type_parameters: (type_parameters)) @local.type.scope
(index_signature (mapped_type_clause)) @local.type.scope ; `[K in Keys]: Row[K]`
; `Row extends List<infer Item> ? Item : never`
(conditional_type
  right: (_) @local.type.scope.from
  consequence: (_) @local.type.scope.to)

; JSX only (plugins/tsx, plugins/javascript).
; `<style>` is an element, whatever this file imports as `style`: an entry of the interface
; that says which there are.
((jsx_opening_element name: (identifier) @local.definition) @local.scope
  (#match? @local.definition "^[a-z]") (#set! local.member_of "IntrinsicElements"))
((jsx_closing_element name: (identifier) @local.definition) @local.scope
  (#match? @local.definition "^[a-z]") (#set! local.member_of "IntrinsicElements"))
((jsx_self_closing_element name: (identifier) @local.definition) @local.scope
  (#match? @local.definition "^[a-z]") (#set! local.member_of "IntrinsicElements"))
