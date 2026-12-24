; Scopes and local bindings for Rust.

[
  (source_file)
  (mod_item)
  (impl_item)
  (trait_item)
  (function_item)
  (function_signature_item)
  (closure_expression)
  (block)
  (for_expression)
  (while_expression)
  (match_arm)
] @local.scope
; A function written in another sees none of its locals.
(block (function_item) @local.scope.closed)
; `if let Some(x) = x { }`: `else` does not see the new `x`.
(if_expression condition: (_) @local.scope.from consequence: (_) @local.scope.to)
; `let x = x + 1` reads the `x` before it, and every `let` makes a variable.
[(let_declaration) (let_condition)] @local.after
(for_expression pattern: (_) @local.declared value: (_) @local.after)

; A name in a pattern is a binding unless it starts with a capital: `None` and
; `MAX` name a variant or a constant, and the grammar gives both the same node.
; `élément` is a binding.
((_pattern/identifier) @local.definition (#not-match? @local.definition "^[A-Z]"))
; What cannot be anything else is one whatever its name: a parameter, `let LIMIT = 1;`,
; `ref X`, `mut X`, `X @ 1..=9`. `let Empty = x;` names a unit struct.
(parameter pattern: (identifier) @local.definition)
(closure_parameters (identifier) @local.definition)
((let_declaration pattern: (identifier) @local.definition)
  (#match? @local.definition "^[A-Z][A-Z0-9_]*$"))
(mut_pattern (identifier) @local.definition)
(ref_pattern (identifier) @local.definition)
(captured_pattern . (identifier) @local.definition)
(const_parameter name: (identifier) @local.definition)
; `Point { x }` binds the field `x` to a variable of its name.
((field_pattern name: (shorthand_field_identifier) @local.definition)
  (#set! local.rename "{old}: {new}"))
(field_pattern name: (shorthand_field_identifier) @local.field) ; the facts have the reference

(identifier) @local.reference
(type_arguments (type_identifier) @local.reference) ; `Grid<N>` with `const N: usize`
((shorthand_field_initializer (identifier) @local.reference)
  (#set! local.rename "{old}: {new}"))
(assignment_expression left: (identifier) @local.reference.write)
(compound_assignment_expr left: (identifier) @local.reference.write)
(function_item name: (identifier) @local.member)
(scoped_identifier name: (identifier) @local.member)
(macro_invocation macro: (identifier) @local.member)
(label (identifier) @local.member)
; What a macro is given is tokens: a name after `.` or `::` is another's, one before
; `=` or `:`, or alone between braces, may be a field's.
(token_tree ["." "::"] . (identifier) @local.member)
(token_tree (identifier) @local.member . "::")
(token_tree (identifier) @local.unsure . ["=" ":"])
(token_tree . "{" . (identifier) @local.unsure . ["," "}"])
(token_tree . "{" "," . (identifier) @local.unsure . ["," "}"])
; `println!("{total}")`; what another macro does with its strings is not known.
((macro_invocation
  macro: (identifier) @_m
  (token_tree [(string_literal) (raw_string_literal)] @local.interpolated))
  (#any-of? @_m "print" "println" "eprint" "eprintln" "format" "format_args" "write" "writeln"
    "panic" "assert" "assert_eq" "assert_ne" "debug_assert" "debug_assert_eq" "debug_assert_ne"
    "todo" "unimplemented" "unreachable"))
(token_tree [(string_literal) (raw_string_literal)] @local.interpolated.unsure)
