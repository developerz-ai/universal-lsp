; Authored here: tree-sitter-perl/tree-sitter-perl ships no tags.scm.

(package_statement
  name: (package) @name) @definition.module

(class_statement
  name: (package) @name) @definition.class

(subroutine_declaration_statement
  name: (bareword) @name) @definition.function

(method_declaration_statement
  name: (bareword) @name) @definition.method

; use constant NAME => value;
(use_statement
  module: (package) @_m (#eq? @_m "constant")
  (list_expression
    .
    (autoquoted_bareword) @name)) @definition.constant

; use parent 'Base'; use base qw(...) is a word list and stays out.
(use_statement
  module: (package) @_m (#any-of? @_m "parent" "base")
  [
    (string_literal content: (string_content) @name)
    (list_expression (string_literal content: (string_content) @name))
  ]) @reference.inherit

(function_call_expression
  function: (function) @name) @reference.call

(ambiguous_function_call_expression
  function: (function) @name) @reference.call

(method_call_expression
  method: (method) @name) @reference.call
