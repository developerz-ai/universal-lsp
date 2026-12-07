; Authored here: camdencheek/tree-sitter-dockerfile ships no tags.scm.
; A named build stage is a section; ARG and ENV names are variables.
(from_instruction
  as: (image_alias) @name) @definition.section

(arg_instruction
  name: (unquoted_string) @name) @definition.variable

(env_pair
  name: (unquoted_string) @name) @definition.variable
