; From nix-community/tree-sitter-nix (MIT, grammar-nix in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed here: the definition is the binding (upstream captured its value),
; a binding to anything but a function is a field, and a call is its
; immediate callee (upstream matched only the head of a two-argument call).
; A name built by interpolation (`"${x}" = ...`) stays unknown.

(binding
  attrpath: (attrpath) @name
  expression: (function_expression)
  (#match? @name "^[A-Za-z_][A-Za-z0-9_'.-]*$")) @definition.function

(binding
  attrpath: (attrpath) @name
  expression: [
    (apply_expression)
    (assert_expression)
    (attrset_expression)
    (binary_expression)
    (float_expression)
    (has_attr_expression)
    (hpath_expression)
    (if_expression)
    (indented_string_expression)
    (integer_expression)
    (let_attrset_expression)
    (let_expression)
    (list_expression)
    (parenthesized_expression)
    (path_expression)
    (rec_attrset_expression)
    (select_expression)
    (spath_expression)
    (string_expression)
    (unary_expression)
    (uri_expression)
    (variable_expression)
    (with_expression)
  ]
  (#match? @name "^[A-Za-z_][A-Za-z0-9_'.-]*$")) @definition.field

(apply_expression
  function: (variable_expression
    name: (identifier) @name)
  (#not-eq? @name "import")) @reference.call

(apply_expression
  function: (select_expression
    attrpath: (attrpath
      attr: (identifier) @name .))) @reference.call
