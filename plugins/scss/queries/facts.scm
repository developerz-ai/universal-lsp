; Extraction facts for SCSS, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; @use "theme/colors"; @forward "src/list"; @import "mixins";
(use_statement . (string_value) @import.source) @import
(forward_statement . (string_value) @import.source) @import
(import_statement . (string_value) @import.source) @import
