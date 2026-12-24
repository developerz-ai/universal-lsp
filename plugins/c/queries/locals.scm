; Scopes and local bindings for C.

[
  (translation_unit)
  (function_definition)
  (compound_statement)
  (for_statement)
] @local.scope
; `int apply(int count);`, `int (*each)(int count)`: names of no use to anyone.
(declaration declarator: (function_declarator parameters: (parameter_list) @local.scope))
(declaration
  declarator: (pointer_declarator declarator: (function_declarator parameters: (parameter_list) @local.scope)))
(function_declarator declarator: (parenthesized_declarator) parameters: (parameter_list) @local.scope)

(parameter_declaration declarator: (identifier) @local.definition)
(declaration declarator: (identifier) @local.definition)
(init_declarator declarator: (identifier) @local.definition)
; `char *name`, `int table[4]`, `char *argv[]`, `int (*each)(int)`.
(pointer_declarator declarator: (identifier) @local.definition)
(array_declarator declarator: (identifier) @local.definition)

(identifier) @local.reference
(assignment_expression left: (identifier) @local.reference.write)
(update_expression argument: (identifier) @local.reference.write)
; `#define NEXT total + 1` in the body.
(preproc_arg) @local.unsure
