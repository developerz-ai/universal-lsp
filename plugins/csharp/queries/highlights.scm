; From tree-sitter/tree-sitter-c-sharp (MIT, grammar-csharp in third_party/manifest.json): queries/highlights.scm.
; Copyright (c) 2014-2023 Max Brunsfeld, Damien Guard, Amaan Qureshi, and contributors.
; SPDX-License-Identifier: MIT
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Changed: calls by a plain, generic or `?.` name are functions; return, qualified
; and delegate types are types; properties and events are properties.

(identifier) @variable

;; Methods

(method_declaration name: (identifier) @function)
(local_function_statement name: (identifier) @function)

;; Namespaces

(qualified_name qualifier: (identifier) @module)
(qualified_name qualifier: (qualified_name name: (identifier) @module))
(namespace_declaration name: (identifier) @module)
(namespace_declaration name: (qualified_name name: (identifier) @module))
(file_scoped_namespace_declaration name: (identifier) @module)
(file_scoped_namespace_declaration name: (qualified_name name: (identifier) @module))
(using_directive (identifier) @module .)
(using_directive (qualified_name name: (identifier) @module) .)

;; Types

(using_directive name: (identifier) @type)
(using_directive "static" (qualified_name name: (identifier) @type) .)
(using_directive "=" (qualified_name name: (identifier) @type) .)
(interface_declaration name: (identifier) @type)
(class_declaration name: (identifier) @type)
(enum_declaration name: (identifier) @type)
(struct_declaration (identifier) @type)
(record_declaration (identifier) @type)
(delegate_declaration name: (identifier) @type)

(generic_name (identifier) @type)
(type_parameter (identifier) @type)
(method_declaration returns: (identifier) @type)
(method_declaration returns: (qualified_name name: (identifier) @type))
(base_list (qualified_name name: (identifier) @type))
(_ type: (qualified_name name: (identifier) @type))
(parameter type: (identifier) @type)
(type_argument_list (identifier) @type)
(as_expression right: (identifier) @type)
(is_expression right: (identifier) @type)

(constructor_declaration name: (identifier) @constructor)
(destructor_declaration name: (identifier) @constructor)

(_ type: (identifier) @type)

(base_list (identifier) @type)

(predefined_type) @type.builtin

;; Properties

(property_declaration name: (identifier) @property)
(event_declaration name: (identifier) @property)
(event_field_declaration
  (variable_declaration (variable_declarator name: (identifier) @property)))

;; Enum
(enum_member_declaration (identifier) @property.definition)

;; Literals

[
  (real_literal)
  (integer_literal)
] @number

[
  (character_literal)
  (string_literal)
  (raw_string_literal)
  (verbatim_string_literal)
  (interpolated_string_expression)
  (interpolation_start)
  (interpolation_quote)
 ] @string

(escape_sequence) @string.escape

[
  (boolean_literal)
  (null_literal)
] @constant.builtin

;; Comments

(comment) @comment

;; Tokens

[
  ";"
  "."
  ","
] @punctuation.delimiter

[
  "--"
  "-"
  "-="
  "&"
  "&="
  "&&"
  "+"
  "++"
  "+="
  "<"
  "<="
  "<<"
  "<<="
  "="
  "=="
  "!"
  "!="
  "=>"
  ">"
  ">="
  ">>"
  ">>="
  ">>>"
  ">>>="
  "|"
  "|="
  "||"
  "?"
  "??"
  "??="
  "^"
  "^="
  "~"
  "*"
  "*="
  "/"
  "/="
  "%"
  "%="
  ":"
  ".."
] @operator

[
  "("
  ")"
  "["
  "]"
  "{"
  "}"
  (interpolation_brace)
]  @punctuation.bracket

;; Keywords

[
  (modifier)
  "this"
  (implicit_type)
] @keyword

[
  "add"
  "alias"
  "as"
  "base"
  "break"
  "case"
  "catch"
  "checked"
  "class"
  "continue"
  "default"
  "delegate"
  "do"
  "else"
  "enum"
  "event"
  "explicit"
  "extern"
  "finally"
  "for"
  "foreach"
  "global"
  "goto"
  "if"
  "implicit"
  "interface"
  "is"
  "lock"
  "namespace"
  "notnull"
  "operator"
  "params"
  "return"
  "remove"
  "sizeof"
  "stackalloc"
  "static"
  "struct"
  "switch"
  "throw"
  "try"
  "typeof"
  "unchecked"
  "using"
  "while"
  "new"
  "await"
  "in"
  "yield"
  "get"
  "set"
  "when"
  "out"
  "ref"
  "from"
  "where"
  "select"
  "record"
  "init"
  "with"
  "let"
  "and"
  "or"
  "not"
] @keyword

;; Attribute

(attribute name: (identifier) @attribute)

;; Parameters

(parameter
  name: (identifier) @variable.parameter)
(implicit_parameter) @variable.parameter

;; Type constraints

(type_parameter_constraints_clause (identifier) @type)

;; Method calls

; Run(), Run<T>(), x.Run(), x.Run<T>(), x?.Run()
(invocation_expression
  function: [(identifier) @function (generic_name (identifier) @function)])
(invocation_expression
  function: (member_access_expression
    name: [(identifier) @function (generic_name (identifier) @function)]))
(invocation_expression
  function: (conditional_access_expression
    (member_binding_expression
      name: [(identifier) @function (generic_name (identifier) @function)]) .))
