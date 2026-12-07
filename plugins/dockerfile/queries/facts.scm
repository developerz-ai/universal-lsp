; Extraction facts for Dockerfiles, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; Environment variables the image sets: ENV NAME=value.
(env_pair
  name: (unquoted_string) @literal.env_var)
