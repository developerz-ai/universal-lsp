; Extraction facts for CMake, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; include(cmake/Warnings.cmake), add_subdirectory(third_party/fmt). A path
; built from a variable stays unknown.
((normal_command
  (identifier) @_command
  (argument_list
    . (argument
      [
        (unquoted_argument) @import.source
        (quoted_argument (quoted_element) @import.source)
      ]))) @import
  (#any-of? @_command "include" "INCLUDE" "add_subdirectory" "ADD_SUBDIRECTORY")
  (#not-match? @import.source "[$]"))

; Environment variables: $ENV{NAME}.
(env_var
  (variable) @literal.env_var)
