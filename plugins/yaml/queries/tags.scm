; Authored here: tree-sitter-grammars/tree-sitter-yaml ships no tags.scm.
; A plain mapping key is a field (the merge key `<<` is not a name); an anchor
; is a variable and an alias reads it. Quoted keys are left out: their
; spelling carries the quotes.
(block_mapping_pair
  key: (flow_node (plain_scalar (string_scalar) @name))
  (#not-eq? @name "<<")) @definition.field

(flow_pair
  key: (flow_node (plain_scalar (string_scalar) @name))) @definition.field

(anchor
  (anchor_name) @name) @definition.variable

(alias
  (alias_name) @name) @reference.read
