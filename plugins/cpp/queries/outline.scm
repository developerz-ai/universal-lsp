; Document outline for C++ (Zed capture names: @item, @name, @context).
(namespace_definition
  "namespace" @context
  name: (_) @name) @item

(class_specifier
  "class" @context
  name: (_) @name
  body: (_)) @item

(struct_specifier
  "struct" @context
  name: (_) @name
  body: (_)) @item

(enum_specifier
  "enum" @context
  name: (_) @name
  body: (_)) @item

(enumerator
  name: (_) @name) @item

(alias_declaration
  "using" @context
  name: (_) @name) @item

(concept_definition
  "concept" @context
  name: (_) @name) @item

(function_definition
  declarator: (function_declarator
    declarator: (_) @name)) @item

(field_declaration_list
  (field_declaration
    declarator: (function_declarator
      declarator: (_) @name)) @item)

(field_declaration_list
  (field_declaration
    declarator: (field_identifier) @name) @item)

(preproc_def
  "#define" @context
  name: (_) @name) @item
