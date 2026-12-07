; From tree-sitter/tree-sitter-python (MIT, third_party/grammars/python/LICENSE): python/queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

(module (expression_statement (assignment left: (identifier) @name) @definition.constant))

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
