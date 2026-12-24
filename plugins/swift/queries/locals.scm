; Scopes and local bindings for Swift.

[
  (source_file)
  (class_body)
  (enum_class_body)
  (protocol_body)
  (function_declaration)
  (init_declaration)
  (deinit_declaration)
  (subscript_declaration)
  (function_body)
  (lambda_literal)
  (computed_property)
  (computed_setter)
  (willset_clause)
  (didset_clause)
  (for_statement)
  (if_statement)
  (while_statement)
  (repeat_while_statement)
  (do_statement)
  (catch_block)
  (switch_entry)
] @local.scope
; `if let x = x { }`: `else` does not see the new `x`.
(if_statement . condition: (_) @local.scope.from (statements) @local.scope.to . "}" . (else))
; Nor does a guard's, but what follows the guard does.
(guard_statement . condition: (_) @local.scope.from (else) @local.scope.to) @local.leak

(parameter external_name: (simple_identifier) name: (simple_identifier) @local.definition)
; `func sum(items: [Int])`: callers spell `items` too.
((parameter . name: (simple_identifier) @local.definition) (#set! local.labelled))
(lambda_parameter name: (simple_identifier) @local.definition)
; `set(value) { ... }`, `willSet(next) { ... }`.
(computed_setter (simple_identifier) @local.definition)
(willset_clause (simple_identifier) @local.definition)
(didset_clause (simple_identifier) @local.definition)
; A function in a function.
(statements (function_declaration name: (simple_identifier) @local.definition.outside))
(for_statement item: (pattern bound_identifier: (simple_identifier) @local.definition))
(for_statement item: (_) @local.declared collection: (_) @local.after.same)
; What an `if`, a `while` or a `guard` binds, by the tokens beside it: a pattern under one of
; those takes ten times as long to compile, and these serve all three.
; `if let total = total` reads the outer `total`.
((value_binding_pattern) . (simple_identifier) @local.definition . ["?" (type_annotation)]?
  . "=" . (_) @local.after.same)
; `if let x {`: the new `x` and the one it is made from, in one word.
((value_binding_pattern) . (simple_identifier) @local.definition @local.unsure . ["," "{" (else)]
  (#set! local.rename "{new} = {old}") (#set! local.from_outer))
; Patterns: `case .paid(let amount)`, `case let (a, b)`, `catch let error as E`.
((pattern
  (value_binding_pattern)
  bound_identifier: (simple_identifier) @local.definition)
  (#not-has-ancestor? @local.definition protocol_property_declaration))
(pattern
  (value_binding_pattern)
  (pattern . (simple_identifier) @local.definition .))
; `if case let .pair(first: a, b) = state`: each clause of it by its own `let`, which the
; names of a plain `case .paid(limit)` do not have.
((value_binding_pattern) . (user_type)? . "." . (simple_identifier) . "("
  . [(simple_identifier) ":" "," (pattern)]*
  . (pattern . (simple_identifier) @local.definition .))
((value_binding_pattern) . (user_type)? . "." . (simple_identifier) . "("
  . [(simple_identifier) ":" "," (pattern)]*
  . (pattern (pattern . (simple_identifier) @local.definition .)))
; `case let .item(item) = item` reads the outer one. Of several names each is seen at once:
; a pattern with an open end on both sides of a name takes cubic time.
((value_binding_pattern) . (user_type)? . "." . (simple_identifier) . "("
  . (pattern . (simple_identifier) @local.definition .) . ")" . "=" . (_) @local.after.same)
; Tuples: `let (a, b) = pair`, `for (key, value) in map`.
(for_statement item: (pattern (pattern . (simple_identifier) @local.definition .)))
; A property inside a body is a local, not a member.
(statements
  (property_declaration
    name: (pattern (pattern . (simple_identifier) @local.definition .))
    . "=" . value: (_) @local.after.same))
(statements
  (property_declaration
    name: (pattern bound_identifier: (simple_identifier) @local.definition)
    . "=" . value: (_) @local.after.same))
(statements
  (property_declaration name: (pattern bound_identifier: (simple_identifier) @local.definition)))
; `[count = total] in`
(capture_list_item
  name: (simple_identifier) @local.definition "=" value: (_) @local.after.same)

(simple_identifier) @local.reference
(directly_assignable_expression . (simple_identifier) @local.reference.write .)
; In `self.ratio = ratio` the name after the dot is a member, never a local; so
; are `.paid`, an argument's label and a tuple's.
(navigation_suffix (simple_identifier) @local.member)
(prefix_expression operation: "." target: (simple_identifier) @local.member)
("." . (simple_identifier) @local.member)
(tuple_expression name: (simple_identifier) @local.member)
(tuple_type_item name: (simple_identifier) @local.member)
(parameter external_name: (simple_identifier) @local.member)
("func" . (simple_identifier) @local.member)
(enum_entry name: (simple_identifier) @local.member)
(enum_type_parameters (simple_identifier) @local.member)
(selector_expression (simple_identifier) @local.member)
(value_argument_label (simple_identifier) @local.label)
