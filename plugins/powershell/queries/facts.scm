; Extraction facts for PowerShell, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; Dot-sourcing a literal relative path: `. ./lib/common.ps1`. A path built
; from $PSScriptRoot or another variable is not a (command_name) and stays
; unknown.
(command
  (command_invokation_operator) @_op
  command_name: (command_name_expr
    (command_name) @import.source)
  (#eq? @_op ".")
  (#match? @import.source "^[.][.]?[/\\\\]")) @import

; Import-Module ./modules/Release.psm1 (a module name resolves by
; $env:PSModulePath, not to a file here).
(command
  command_name: (command_name) @_command
  command_elements: (command_elements
    . (command_argument_sep)
    . (generic_token) @import.source)
  (#any-of? @_command "Import-Module" "import-module" "ipmo")
  (#match? @import.source "^[.][.]?[/\\\\]")) @import
