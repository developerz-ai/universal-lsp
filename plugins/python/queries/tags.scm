; From tree-sitter/tree-sitter-python (MIT, grammar-python in third_party/manifest.json): python/queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: a name is a constant by its spelling, `LIMIT` (PEP 8); others are variables. They start
; at the statement, not at the module, where they are open until the file ends.

((expression_statement (assignment left: (identifier) @name) @definition.variable) @_statement
  (#has-parent? @_statement module))
((expression_statement (assignment left: (identifier) @name) @definition.constant) @_statement
  (#match? @name "^_*[A-Z][A-Z0-9_]*$") (#has-parent? @_statement module))

(class_definition
  name: (identifier) @name) @definition.class

(function_definition
  name: (identifier) @name) @definition.function

(call
  function: [
      (identifier) @name
      (attribute
        attribute: (identifier) @name)
  ]) @reference.call
