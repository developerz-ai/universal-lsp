; Document outline for TypeScript (Zed capture names: @item, @name, @context).
; Shared with plugins/tsx.
(internal_module
  "namespace" @context
  name: (_) @name) @item

(interface_declaration
  "interface" @context
  name: (_) @name) @item

(type_alias_declaration
  "type" @context
  name: (_) @name) @item

(enum_declaration
  "enum" @context
  name: (_) @name) @item

(class_declaration
  "class" @context
  name: (_) @name) @item

(abstract_class_declaration
  "abstract" @context
  "class" @context
  name: (_) @name) @item

(function_declaration
  "async"? @context
  "function" @context
  name: (_) @name) @item

(generator_function_declaration
  "async"? @context
  "function" @context
  name: (_) @name) @item

(method_definition
  ["get" "set" "async"]? @context
  name: (_) @name) @item

(abstract_method_signature
  name: (_) @name) @item

(public_field_definition
  name: (_) @name) @item

(property_signature
  name: (_) @name) @item

(method_signature
  name: (_) @name) @item

(program
  [
    (lexical_declaration
      ["const" "let"] @context
      (variable_declarator
        name: (identifier) @name) @item)
    (export_statement
      (lexical_declaration
        ["const" "let"] @context
        (variable_declarator
          name: (identifier) @name) @item))
  ])

(call_expression
  function: (identifier) @context (#any-of? @context "describe" "suite" "context" "it" "test" "specify")
  arguments: (arguments . (string (string_fragment) @name))) @item

(enum_body
  name: (property_identifier) @name @item)

(enum_body
  (enum_assignment
    name: (property_identifier) @name) @item)
