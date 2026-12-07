; Document outline for HCL (Zed capture names: @item, @name, @context):
; blocks by type and labels, and the entries of a Terraform `locals` block.
(block
  (identifier) @context
  (string_lit (template_literal) @name)*) @item

(block
  (identifier) @_type
  (body
    (attribute
      (identifier) @name) @item)
  (#eq? @_type "locals"))
