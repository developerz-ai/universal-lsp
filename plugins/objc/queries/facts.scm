; Extraction facts for Objective-C, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; #import "Order.h" and #include "money.h" (one node type for both).
(preproc_include path: (_) @import.source) @import

; Environment variables: getenv("X").
(call_expression
  function: (identifier) @_g (#eq? @_g "getenv")
  arguments: (argument_list . (string_literal) @literal.env_var))
