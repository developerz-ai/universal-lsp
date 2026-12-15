; Authored here: definitions and references of Starlark (Bazel BUILD files and
; .bzl extensions) over the Python grammar. Capture vocabulary:
; analysis/include/analysis/extract/rules.hpp.

; def my_macro(name, **kwargs): ...
(function_definition
  name: (identifier) @name) @definition.function

; my_rule = rule(implementation = _impl): called like a function.
(module
  (expression_statement
    (assignment
      left: (identifier) @name
      right: (call
        function: (identifier) @_kind
        (#any-of? @_kind "rule" "macro" "repository_rule" "module_extension" "aspect" "provider"))) @definition.function))

; DEFAULT_COPTS = ["-Wall"]
(module
  (expression_statement
    (assignment
      left: (identifier) @name
      right: [(string) (integer) (list) (dictionary) (true) (false) (none)]) @definition.constant))

; cc_library(name = "util", ...): a target, named by its `name` argument. In
; MODULE.bazel and WORKSPACE a `name` is a module's, not a target's.
(module
  (expression_statement
    (call
      function: (_) @_rule (#not-any-of? @_rule "module" "bazel_dep" "workspace")
      arguments: (argument_list
        (keyword_argument
          name: (identifier) @_key (#eq? @_key "name")
          value: (string (string_content) @name)))) @definition.constant))

(call
  function: (identifier) @name) @reference.call

(call
  function: (attribute
    attribute: (identifier) @name)) @reference.call
