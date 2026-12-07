; Authored here: tree-sitter-grammars/tree-sitter-objc ships no tags.scm.
; A method is named by the first keyword of its selector (`addLine` for
; -addLine:quantity:), in definitions and in message sends alike. An
; @interface, its categories and the @implementation each define the class.

(class_interface . (identifier) @name) @definition.class
(class_implementation . (identifier) @name) @definition.class
(protocol_declaration . (identifier) @name) @definition.interface

(method_declaration (method_type) . (identifier) @name) @definition.method
(method_definition (method_type) . (identifier) @name) @definition.method

(property_declaration
  (struct_declaration
    (struct_declarator
      [
        (identifier) @name
        (pointer_declarator declarator: (identifier) @name)
      ]))) @definition.field

(function_definition
  declarator: (function_declarator declarator: (identifier) @name)) @definition.function
(function_definition
  declarator: (pointer_declarator
    declarator: (function_declarator declarator: (identifier) @name))) @definition.function

(type_definition declarator: (type_identifier) @name) @definition.type
(enumerator name: (identifier) @name) @definition.constant

(class_interface superclass: (identifier) @name) @reference.inherit

(call_expression function: (identifier) @name) @reference.call
(message_expression receiver: (_) . method: (identifier) @name) @reference.call
