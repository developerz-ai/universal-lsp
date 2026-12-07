; Authored here: tree-sitter-grammars/tree-sitter-toml ships no tags.scm.
; A table header is a section, a key is a field. Quoted keys are left out:
; their spelling carries the quotes.
(table
  . [(bare_key) (dotted_key)] @name) @definition.section

(table_array_element
  . [(bare_key) (dotted_key)] @name) @definition.section

(pair
  . [(bare_key) (dotted_key)] @name) @definition.field
