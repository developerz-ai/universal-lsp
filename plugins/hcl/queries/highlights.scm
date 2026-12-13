; Authored here: tree-sitter-grammars/tree-sitter-hcl ships no highlights.scm.
(comment) @comment

; Generic first: the last pattern on a node wins.
[
  (string_lit)
  (quoted_template)
  (heredoc_template)
] @string

(variable_expr
  (identifier) @variable)

(block
  (identifier) @keyword)

(block
  (string_lit) @type)

(attribute
  (identifier) @property)

(object_elem
  key: (expression
    (variable_expr
      (identifier) @property)))

((variable_expr
  (identifier) @variable.builtin)
  (#any-of? @variable.builtin
    "var" "local" "module" "data" "each" "count" "self" "path" "terraform"))

(get_attr
  (identifier) @property)

(function_call
  (identifier) @function)

(heredoc_identifier) @label

(numeric_lit) @number

[
  (bool_lit)
  (null_lit)
] @constant.builtin

[
  (template_interpolation_start)
  (template_interpolation_end)
  (template_directive_start)
  (template_directive_end)
  (strip_marker)
] @punctuation.special

[
  "for"
  "in"
  "if"
  "else"
  "endif"
  "endfor"
] @keyword

[
  "!"
  "!="
  "%"
  "&&"
  "*"
  "+"
  "-"
  "/"
  "<"
  "<="
  "="
  "=="
  "=>"
  ">"
  ">="
  "?"
  "||"
  (ellipsis)
] @operator

[
  "."
  ".*"
  ","
  "[*]"
  ":"
] @punctuation.delimiter

[
  "("
  ")"
  "["
  "]"
  (block_start)
  (block_end)
  (object_start)
  (object_end)
  (tuple_start)
  (tuple_end)
] @punctuation.bracket
