; From coder3101/tree-sitter-proto (MIT, grammar-proto in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed here: an enum is a `type` (upstream's `definition.enum` is not in
; the vocabulary); message fields are added.

(package
  (full_ident) @name) @definition.module

(message
  (message_name
    (identifier) @name)) @definition.class

(group
  (message_name
    (identifier) @name)) @definition.class

(enum
  (enum_name
    (identifier) @name)) @definition.type

(enum_field
  (identifier) @name) @definition.constant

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
