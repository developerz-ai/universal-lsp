; Authored here: Starlark imports and tests, run after tags.scm (capture
; vocabulary: analysis/include/analysis/extract/rules.hpp).

; load("//pkg:defs.bzl", "cc_wrapper", alias = "original"): the first string is
; the spec, every later string and every keyword a bound name. A Bazel label
; maps to a file by the workspace's package layout, which no resolver table
; states, so the plugin declares no imports.resolvers: the import is recorded
; and left unresolved.
(call
  function: (identifier) @_load (#eq? @_load "load")
  arguments: (argument_list . (string) @import.source)) @import
(call
  function: (identifier) @_load (#eq? @_load "load")
  arguments: (argument_list . (string) (string (string_content) @import.name))) @import
(call
  function: (identifier) @_load (#eq? @_load "load")
  arguments: (argument_list (keyword_argument name: (identifier) @import.name))) @import

; sh_test(name = "util_test", ...): every rule whose name ends in _test.
(call
  function: (identifier) @_rule (#match? @_rule "_test$")
  arguments: (argument_list
    (keyword_argument
      name: (identifier) @_key (#eq? @_key "name")
      value: (string (string_content) @name)))) @test
