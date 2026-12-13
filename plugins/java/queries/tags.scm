; From tree-sitter/tree-sitter-java (MIT, grammar-java in third_party/manifest.json): java/queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: upstream reads every `type_list` as implemented interfaces, the
; `permits` list of a sealed type included, which names its subtypes. The
; supertypes are stated in facts.scm, generic and qualified ones too.

(class_declaration
  name: (identifier) @name) @definition.class

(method_declaration
  name: (identifier) @name) @definition.method

(method_invocation
  name: (identifier) @name
  arguments: (argument_list) @reference.call)

(interface_declaration
  name: (identifier) @name) @definition.interface

(object_creation_expression
  type: (type_identifier) @name) @reference.class
