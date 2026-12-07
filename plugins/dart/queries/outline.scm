; Document outline for Dart (Zed capture names: @item, @name, @context).
(class_definition
  "class" @context
  name: (identifier) @name) @item

(mixin_declaration
  (mixin) @context
  .
  (identifier) @name) @item

(extension_declaration
  "extension" @context
  name: (identifier) @name) @item

(enum_declaration
  "enum" @context
  name: (identifier) @name) @item

(enum_constant
  name: (identifier) @name) @item

(type_alias
  "typedef" @context
  .
  (type_identifier) @name
  .
  ["=" (type_parameters)]) @item

(program
  (function_signature
    name: (identifier) @name) @item)

(method_signature
  [
    (function_signature name: (identifier) @name)
    (getter_signature "get" @context name: (identifier) @name)
    (setter_signature "set" @context name: (identifier) @name)
    (constructor_signature name: (identifier) @name . (formal_parameter_list))
    (factory_constructor_signature "factory" @context (identifier) @name . (formal_parameter_list))
  ]) @item

(declaration
  [
    (function_signature name: (identifier) @name)
    (constructor_signature name: (identifier) @name . (formal_parameter_list))
  ]) @item

(class_body
  (declaration
    (initialized_identifier_list
      (initialized_identifier . (identifier) @name))) @item)
