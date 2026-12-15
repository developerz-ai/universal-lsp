; Document outline for C# (Zed capture names: @item, @name, @context).
(namespace_declaration
  "namespace" @context
  name: (_) @name) @item

(file_scoped_namespace_declaration
  "namespace" @context
  name: (_) @name) @item

(class_declaration
  "class" @context
  name: (identifier) @name) @item

(record_declaration
  "record" @context
  name: (identifier) @name) @item

(struct_declaration
  "struct" @context
  name: (identifier) @name) @item

(interface_declaration
  "interface" @context
  name: (identifier) @name) @item

(enum_declaration
  "enum" @context
  name: (identifier) @name) @item

(enum_member_declaration
  name: (identifier) @name) @item

(method_declaration
  name: (identifier) @name) @item

(constructor_declaration
  name: (identifier) @name) @item

(property_declaration
  name: (identifier) @name) @item

(field_declaration
  (variable_declaration
    (variable_declarator
      name: (identifier) @name))) @item

(local_function_statement
  name: (identifier) @name) @item

(delegate_declaration
  "delegate" @context
  name: (identifier) @name) @item

(event_field_declaration
  "event" @context
  (variable_declaration
    (variable_declarator
      name: (identifier) @name))) @item

(event_declaration
  "event" @context
  name: (identifier) @name) @item

(indexer_declaration
  "this" @name) @item

(operator_declaration
  "operator" @context
  operator: _ @name) @item
