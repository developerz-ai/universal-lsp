; Extraction facts for HCL, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; Terraform: module "network" { source = "./modules/network" }. A registry or
; git source names no file here and stays external.
(block
  (identifier) @_type
  (string_lit (template_literal) @import.name)
  (body
    (attribute
      (identifier) @_attr
      (expression
        (literal_value
          (string_lit (template_literal) @import.source)))))
  (#eq? @_type "module")
  (#eq? @_attr "source")) @import
