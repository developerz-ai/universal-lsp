; Extraction facts for CSS, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; @import "reset.css"; @import url("theme/colors.css");
(import_statement . (string_value) @import.source) @import
(import_statement
  . (call_expression
    (function_name) @_f (#eq? @_f "url")
    (arguments . (string_value) @import.source))) @import
