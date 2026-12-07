; Document outline for JavaScript (Zed capture names: @item, @name, @context).
(class_declaration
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
  "static"? @context
  ["get" "set" "async"]? @context
  name: (_) @name) @item

(field_definition
  "static"? @context
  property: (_) @name) @item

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
