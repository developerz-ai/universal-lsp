; Document outline for Dockerfiles (Zed capture names: @item, @name, @context):
; one item per build stage.
(from_instruction
  "FROM" @context
  (image_spec) @name
  (image_alias)? @name) @item
