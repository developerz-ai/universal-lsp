; Authored here: tree-sitter-grammars/tree-sitter-make ships no tags.scm.
; A target is a function, a variable (or `define`) is a variable. Special
; targets (.PHONY) and pattern rules (%.o) name no single target.
(rule
  (targets (word) @name)
  (#not-match? @name "^\\.[A-Z_]+$")
  (#not-match? @name "%")) @definition.function

(variable_assignment
  name: (word) @name) @definition.variable

(define_directive
  name: (word) @name) @definition.variable

(variable_reference
  (word) @name) @reference.read

; A prerequisite names another target (or a file, which then resolves to nothing).
(rule
  (targets (word) @_target)
  (prerequisites (word) @name)
  (#not-match? @_target "^\\.[A-Z_]+$")
  (#not-match? @name "%")) @reference.call
