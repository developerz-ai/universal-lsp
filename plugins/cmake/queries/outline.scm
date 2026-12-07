; Document outline for CMake (Zed capture names: @item, @name, @context).
(function_def
  (function_command
    (function) @context
    (argument_list
      . (argument) @name))) @item

(macro_def
  (macro_command
    (macro) @context
    (argument_list
      . (argument) @name))) @item

((normal_command
  (identifier) @context
  (argument_list
    . (argument) @name)) @item
  (#any-of? @context
    "project" "add_library" "add_executable" "add_custom_target" "add_subdirectory"))
