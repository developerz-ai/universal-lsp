; Scopes and local bindings for Python.

; A name a function assigns anywhere is its own from its first line on.
[
  (module)
  (class_definition)
  (list_comprehension)
  (dictionary_comprehension)
  (set_comprehension)
  (generator_expression)
  (type_alias_statement)
] @local.scope.whole
[(function_definition) (lambda)] @local.scope.whole @local.scope.function
; Its own statements see what a class body binds; a method, a lambda or a comprehension
; in it does not.
(class_definition body: (block) @local.scope.class)
; Read before the function is called, or the comprehension entered.
(default_parameter value: (_) @local.outside)
(typed_default_parameter value: (_) @local.outside)
(typed_default_parameter type: (_) @local.outside)
(typed_parameter type: (_) @local.outside)
(function_definition return_type: (_) @local.outside)
(class_definition superclasses: (_) @local.outside)
(list_comprehension body: (_) . (for_in_clause right: (_) @local.outside))
(set_comprehension body: (_) . (for_in_clause right: (_) @local.outside))
(dictionary_comprehension body: (_) . (for_in_clause right: (_) @local.outside))
(generator_expression body: (_) . (for_in_clause right: (_) @local.outside))
(global_statement (identifier) @local.file)
(nonlocal_statement (identifier) @local.outer)

((parameters (identifier) @local.definition) (#set! local.labelled))
((default_parameter name: (identifier) @local.definition) (#set! local.labelled))
((typed_parameter (identifier) @local.definition) (#set! local.labelled))
((typed_default_parameter name: (identifier) @local.definition) (#set! local.labelled))
(list_splat_pattern (identifier) @local.definition)
(dictionary_splat_pattern (identifier) @local.definition)
(lambda_parameters (identifier) @local.definition)
(assignment left: (identifier) @local.definition)
(augmented_assignment left: (identifier) @local.definition)
(pattern_list (identifier) @local.definition)
(tuple_pattern (identifier) @local.definition)
(list_pattern (identifier) @local.definition)
(for_statement left: (identifier) @local.definition)
(for_in_clause left: (identifier) @local.definition)
; `with open(path) as file:`, `except ValueError as error:`, `with pair() as (a, b):`
(as_pattern_target [
  (identifier) @local.definition
  (tuple (identifier) @local.definition)
  (list (identifier) @local.definition)])
; `if (found := walk(child)) is not None:`, also out of a comprehension.
(named_expression name: (identifier) @local.definition @local.hoisted)
; `case [first, *rest]:`, `case Point(x, y=top):`. A dotted name is read.
(case_pattern (dotted_name . (identifier) @local.definition .))
(union_pattern (dotted_name . (identifier) @local.definition .))
(keyword_pattern (dotted_name . (identifier) @local.definition .))
(splat_pattern (identifier) @local.definition)
(case_pattern (as_pattern (identifier) @local.definition .))
; `type Box[T] = list[T]`: the alias has its own `T`.
(type_alias_statement
  left: (type (generic_type (type_parameter (type (identifier) @local.definition)))))
; A function or a class is the scope's around it.
(function_definition name: (identifier) @local.definition.outside)
(class_definition name: (identifier) @local.definition.outside)
(import_statement name: (dotted_name . (identifier) @local.definition))
(import_from_statement name: (dotted_name (identifier) @local.definition))
(aliased_import alias: (identifier) @local.definition)
; `from lib.parts import Till as Base`, `import lib.parts`: the other names are of the modules.
(import_from_statement module_name: (dotted_name (identifier) @local.member))
(relative_import (dotted_name (identifier) @local.member))
(aliased_import name: (dotted_name (identifier) @local.member))
(import_statement name: (dotted_name (identifier) (identifier) @local.member))

(identifier) @local.reference
(attribute attribute: (identifier) @local.member)
(keyword_pattern . (identifier) @local.member)
; Keyword argument names designate a parameter of the callee, not a local.
(keyword_argument name: (identifier) @local.label)
