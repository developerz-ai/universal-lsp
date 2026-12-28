; Extraction facts for Make, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; include config.mk / -include local.mk; each file of `include a.mk b.mk` is its own import. A
; name built from a variable is not a (word) and stays unknown.
(include_directive
  filenames: (list (word) @import.source @import))
