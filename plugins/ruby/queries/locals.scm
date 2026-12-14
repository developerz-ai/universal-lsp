; Scopes and local bindings for Ruby. Backs tags.scm's `#is-not? local`: a
; bare identifier is a call unless a parameter or assignment in an enclosing
; scope defined it first.

[(method) (singleton_method) (block) (do_block) (lambda) (class) (module)] @local.scope
; `def level=(v)`: the `level` in the name is no use of the getter `level`.
(setter (identifier) @local.definition) @local.scope
(method_parameters (identifier) @local.definition)
(lambda_parameters (identifier) @local.definition)
(block_parameters (identifier) @local.definition)
(optional_parameter name: (identifier) @local.definition)
(keyword_parameter name: (identifier) @local.definition)
(splat_parameter name: (identifier) @local.definition)
(hash_splat_parameter name: (identifier) @local.definition)
(block_parameter name: (identifier) @local.definition)
(assignment left: (identifier) @local.definition)
(operator_assignment left: (identifier) @local.definition)
(left_assignment_list (identifier) @local.definition)
(exception_variable (identifier) @local.definition)
