; C++ fact extraction queries
; These queries extract symbols, references, and namespace constructs from C++ source.

; --- Namespaces ---
(namespace_definition
  name: (namespace_identifier) @namespace.name
  body: (declaration_list) @namespace.body)

; --- Namespace aliases ---
; namespace fs = std::filesystem;
; namespace_alias_definition: 'namespace' field('name', _namespace_identifier) '=' choice(_namespace_identifier, nested_namespace_specifier) ';'
; Capture name (field 'name') and target (unnamed child after '=')
; The _namespace_identifier is either identifier or namespace_identifier
; The target is _namespace_identifier or nested_namespace_specifier
(namespace_alias_definition
  name: (_) @namespace_alias.name
  (_) @namespace_alias.target)

; --- Inline namespaces ---
; inline namespace v1 { ... }
(namespace_definition
  "inline" @inline_namespace.inline_keyword
  name: (namespace_identifier) @inline_namespace.name
  body: (declaration_list))

; Also match nested_namespace_specifier as name for inline namespaces
(namespace_definition
  "inline" @inline_namespace.inline_keyword
  name: (nested_namespace_specifier) @inline_namespace.name
  body: (declaration_list))

; --- Using directives and declarations ---
; using namespace foo;
(using_declaration
  "namespace"
  (identifier) @namespace_using_directive.ns)
(using_declaration
  "namespace"
  (qualified_identifier) @namespace_using_directive.ns)

; using foo::bar;
(using_declaration
  (qualified_identifier) @namespace_using_declaration.target)

; using enum foo::E;
(using_declaration
  "enum"
  (qualified_identifier) @using_enum.target)

; using identifier;
(using_declaration
  (identifier) @namespace_using_declaration.target)

; Also capture using declaration at namespace level with qualified_identifier
(using_declaration
  (qualified_identifier) @namespace_using_declaration.target)

; --- Class-scope using declarations ---
; using Base::f; (inside a class)
(class_specifier
  body: (field_declaration_list
    (using_declaration
      (qualified_identifier) @class_scope_using.target)))

; Also capture using declarations in struct_specifier
(struct_specifier
  body: (field_declaration_list
    (using_declaration
      (qualified_identifier) @class_scope_using.target)))

; Namespace-scope using declarations (using Base::f; at file/namespace level)
(using_declaration
  (qualified_identifier) @namespace_using_declaration.target)

; --- Block-scope using (inside functions, lambdas, etc.) ---
; using namespace outer;
(compound_statement
  (using_declaration
    "namespace"
    (qualified_identifier) @block_scope_using.namespace))

; using foo::bar; inside a block
(compound_statement
  (using_declaration
    (qualified_identifier) @block_scope_using.target))

; Also capture using identifier in blocks
(compound_statement
  (using_declaration
    (identifier) @block_scope_using.target))

; Also capture in lambda expressions (compound_statement inside lambda)
(lambda_expression
  body: (compound_statement
    (using_declaration
      "namespace"
      (qualified_identifier) @block_scope_using.namespace)))

(lambda_expression
  body: (compound_statement
    (using_declaration
      (qualified_identifier) @block_scope_using.target)))

(lambda_expression
  body: (compound_statement
    (using_declaration
      (identifier) @block_scope_using.target)))

; --- Function definitions ---
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @func.name)
  body: (compound_statement) @func.body)

; --- Class definitions ---
(class_specifier
  name: (type_identifier) @class.name
  body: (field_declaration_list) @class.body)

; struct definitions
(struct_specifier
  name: (type_identifier) @struct.name
  body: (field_declaration_list) @struct.body)

; enum definitions
(enum_specifier
  name: (type_identifier) @enum.name
  body: (enumerator_list) @enum.body)

; --- Variable declarations ---
(declaration
  declarator: (init_declarator
    declarator: (identifier) @var.name))

; --- Method definitions in classes ---
(function_definition
  declarator: (function_declarator
    declarator: (qualified_identifier
      name: (identifier) @method.name)))

; --- References ---
; Qualified identifiers: foo::bar::baz
(qualified_identifier
  (namespace_identifier) @ref.ns
  (identifier) @ref.name)

; Simple identifier references
(identifier) @identifier

; --- Includes ---
(preproc_include
  path: (string_literal) @include.path)

; --- Template ---
(template_declaration
  (template_parameter_list) @template.params
  (_) @template.decl)