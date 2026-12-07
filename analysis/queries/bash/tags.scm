; Authored here: tree-sitter-bash ships no tags.scm upstream
; (third_party/manifest.json points here).
(function_definition
  name: (word) @name) @definition.function

(command
  name: (command_name
    (word) @name)) @reference.call
