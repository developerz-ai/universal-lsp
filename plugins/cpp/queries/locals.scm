; Scopes and local bindings for C++.

[
  (translation_unit)
  (namespace_definition)
  (class_specifier)
  (struct_specifier)
  (template_declaration)
  (function_definition)
  (lambda_expression)
  (compound_statement)
  (for_statement)
  (for_range_loop)
  (if_statement)
  (while_statement)
  (switch_statement)
  (catch_clause)
] @local.scope
; `int apply(int count);`, `int (*each)(int count)`: names of no use to anyone.
(_ declarator: (function_declarator parameters: (parameter_list) @local.scope) ";")
(_ declarator: (pointer_declarator (function_declarator parameters: (parameter_list) @local.scope)) ";")
(_ declarator: (reference_declarator (function_declarator parameters: (parameter_list) @local.scope)) ";")
(function_declarator declarator: (parenthesized_declarator) parameters: (parameter_list) @local.scope)

(parameter_declaration declarator: (identifier) @local.definition)
(optional_parameter_declaration declarator: (identifier) @local.definition)
(variadic_declarator (identifier) @local.definition)
(declaration declarator: (identifier) @local.definition)
(init_declarator declarator: (identifier) @local.definition)
(for_range_loop declarator: (identifier) @local.definition)
; `const T& item`, `T* node`, `int table[4]`, `auto [key, value]`.
(reference_declarator (identifier) @local.definition)
(pointer_declarator declarator: (identifier) @local.definition)
(array_declarator declarator: (identifier) @local.definition)
(structured_binding_declarator (identifier) @local.definition)
; `for (auto& item : item.children())`, `[total = total + 1]` read the outer name.
(for_range_loop declarator: (_) @local.declared right: (_) @local.after.same)
(lambda_capture_initializer
  left: (identifier) @local.definition right: (_) @local.after.same)
; `Point corner(left, top);` parses as a function's declaration; with variables of
; those names it is a variable.
(compound_statement
  (declaration
    type: [(type_identifier) (qualified_identifier) (template_type)]
    declarator: (function_declarator
      declarator: (identifier) @local.definition
      parameters: (parameter_list . (parameter_declaration type: (type_identifier) !declarator)))))
(compound_statement
  (declaration
    declarator: (function_declarator
      parameters: (parameter_list
        (parameter_declaration type: (type_identifier) @local.reference !declarator)))))

(identifier) @local.reference
(assignment_expression left: (identifier) @local.reference.write)
(update_expression argument: (identifier) @local.reference.write)
(qualified_identifier name: (identifier) @local.member)
(enumerator name: (identifier) @local.member)
; `#define NEXT total + 1` in the body.
(preproc_arg) @local.unsure
