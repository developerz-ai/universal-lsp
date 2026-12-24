; Scopes and local bindings for Ruby. Backs tags.scm's `#is-not? local`: a
; bare identifier is a call unless a parameter or assignment in an enclosing
; scope defined it first.

[(block) (do_block) (lambda)] @local.scope
; `def`, `class` and `module` see no variable around them.
[(program) (method) (singleton_method) (class) (module) (singleton_class)] @local.scope.closed
; `def level=(v)`: the `level` in the name is no use of the getter `level`.
(setter (identifier) @local.definition) @local.scope
(setter (identifier) @local.member)
(method_parameters (identifier) @local.definition)
(lambda_parameters (identifier) @local.definition)
(block_parameters (identifier) @local.definition)
(destructured_parameter (identifier) @local.definition)
(optional_parameter name: (identifier) @local.definition)
((keyword_parameter name: (identifier) @local.definition) (#set! local.labelled))
(splat_parameter name: (identifier) @local.definition)
(hash_splat_parameter name: (identifier) @local.definition)
(block_parameter name: (identifier) @local.definition)
; A block that assigns a name the method has writes the method's.
(assignment left: (identifier) @local.definition.assigned)
(operator_assignment left: (identifier) @local.definition.assigned)
(left_assignment_list (identifier) @local.definition.assigned)
(destructured_left_assignment (identifier) @local.definition.assigned)
(rest_assignment (identifier) @local.definition.assigned)
(for pattern: (identifier) @local.definition.assigned)
(exception_variable (identifier) @local.definition.assigned)
; `in [first, *rest]`, `in { name: String => name }`, `in { name: }`.
(in_clause pattern: (identifier) @local.definition.assigned)
(match_pattern pattern: (identifier) @local.definition.assigned)
(array_pattern (identifier) @local.definition.assigned)
(find_pattern (identifier) @local.definition.assigned)
(alternative_pattern (identifier) @local.definition.assigned)
(as_pattern name: (identifier) @local.definition.assigned)
(keyword_pattern value: (identifier) @local.definition.assigned)
((keyword_pattern key: (hash_key_symbol) @local.definition.assigned !value) (#set! local.member))

(identifier) @local.reference
(call method: (identifier) @local.member)
(method name: (identifier) @local.member)
(singleton_method name: (identifier) @local.member)
(alias (identifier) @local.member)
(undef (identifier) @local.member)
(argument_list (pair key: [(hash_key_symbol) (simple_symbol)] @local.label value: (_)))
; `call(name:)`: a key and the variable in one word.
(pair key: (hash_key_symbol) @local.unsure !value)
