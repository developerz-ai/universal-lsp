; Authored here: airbus-cert/tree-sitter-powershell ships no tags.scm.
; Functions and filters are functions. A class property is left out: its only spelling is
; `$Name`, which is not how it is referenced (`$this.Name`).
(function_statement
  (function_name) @name) @definition.function

(class_statement
  (simple_name) @name) @definition.class

(class_method_definition
  (simple_name) @name) @definition.method

(enum_statement
  (simple_name) @name) @definition.enum

(enum_member
  (simple_name) @name) @definition.enum_member

; Get-ReleaseTag -Version 1 (`. ./file.ps1` and `& $cmd` name no command).
(command
  command_name: (command_name) @name) @reference.call

; $release.Tag(), [Release]::new()
(invokation_expression
  (member_name
    (simple_name) @name)) @reference.call

(type_name
  (type_identifier) @name) @reference.type
