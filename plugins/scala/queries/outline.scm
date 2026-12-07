; Document outline for Scala (Zed capture names: @item, @name, @context).
(package_clause
  "package" @context
  name: (package_identifier) @name) @item

(trait_definition
  "trait" @context
  name: (identifier) @name) @item

(class_definition
  "class" @context
  name: (identifier) @name) @item

(object_definition
  "object" @context
  name: (identifier) @name) @item

(enum_definition
  "enum" @context
  name: (identifier) @name) @item

(simple_enum_case
  name: (identifier) @name) @item

(full_enum_case
  name: (identifier) @name) @item

(type_definition
  "type" @context
  name: (type_identifier) @name) @item

(compilation_unit
  [
    (function_definition "def" @context name: (identifier) @name)
    (function_declaration "def" @context name: (identifier) @name)
    (val_definition "val" @context pattern: (identifier) @name)
    (var_definition "var" @context pattern: (identifier) @name)
  ] @item)

(template_body
  [
    (function_definition "def" @context name: (identifier) @name)
    (function_declaration "def" @context name: (identifier) @name)
    (val_definition "val" @context pattern: (identifier) @name)
    (var_definition "var" @context pattern: (identifier) @name)
  ] @item)
