; Authored here: tree-sitter/tree-sitter-bash ships no tags.scm. Functions, and
; every command as a call (third_party/manifest.json points here).
(function_definition
  name: (word) @name) @definition.function

(command
  name: (command_name
    (word) @name)) @reference.call
