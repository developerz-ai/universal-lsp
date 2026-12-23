; From coder3101/tree-sitter-proto (MIT, grammar-proto in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed here: a message is a struct; message fields are added.

(package
  (full_ident) @name) @definition.module

(message
  (message_name
    (identifier) @name)) @definition.struct

(group
  (message_name
    (identifier) @name)) @definition.struct

(enum
  (enum_name
    (identifier) @name)) @definition.enum

(enum_field
  (identifier) @name) @definition.enum_member

(field
  (identifier) @name) @definition.field

(service
  (service_name
    (identifier) @name)) @definition.interface

(rpc
  (rpc_name
    (identifier) @name)) @definition.method

; The last segment of a qualified name is the referenced type.
(message_or_enum_type
  (identifier) @name .) @reference.type

(extend
  (full_ident
    (identifier) @name .)) @reference.type
