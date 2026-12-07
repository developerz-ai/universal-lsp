; Authored here: uyha/tree-sitter-cmake ships no tags.scm.
; function() and macro() define a function and a macro; set()/option() define
; a variable; add_library/add_executable/add_custom_target define a target,
; kept as a module (a link unit). Only a literal first argument names
; something: `${name}` stays unknown.
(function_def
  (function_command
    (argument_list
      . (argument (unquoted_argument) @name)))
  (#match? @name "^[A-Za-z_][A-Za-z0-9_]*$")) @definition.function

(macro_def
  (macro_command
    (argument_list
      . (argument (unquoted_argument) @name)))
  (#match? @name "^[A-Za-z_][A-Za-z0-9_]*$")) @definition.macro

((normal_command
  (identifier) @_command
  (argument_list
    . (argument (unquoted_argument) @name))) @definition.variable
  (#any-of? @_command "set" "SET" "option" "OPTION")
  (#match? @name "^[A-Za-z_][A-Za-z0-9_]*$"))

((normal_command
  (identifier) @_command
  (argument_list
    . (argument (unquoted_argument) @name))) @definition.module
  (#any-of? @_command
    "add_library" "ADD_LIBRARY" "add_executable" "ADD_EXECUTABLE"
    "add_custom_target" "ADD_CUSTOM_TARGET")
  (#match? @name "^[A-Za-z_][A-Za-z0-9_.+-]*$"))

(normal_command
  (identifier) @name) @reference.call

(normal_var
  (variable) @name) @reference.read

; target_link_libraries(app PRIVATE core): the targets, not the keywords.
((normal_command
  (identifier) @_command
  (argument_list
    (argument (unquoted_argument) @name))) @reference.read
  (#any-of? @_command "target_link_libraries" "add_dependencies")
  (#match? @name "^[A-Za-z_][A-Za-z0-9_.+-]*$")
  (#not-any-of? @name "PRIVATE" "PUBLIC" "INTERFACE"))
