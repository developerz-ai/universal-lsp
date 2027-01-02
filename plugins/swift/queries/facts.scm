; Extraction facts for Swift, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; import Foundation — a module, never a file.
(import_declaration (identifier) @import.source) @import
; @testable import App — it shows what is internal too, which the module as the
; import's name says (no other Swift import has a name).
(import_declaration
  (modifiers (attribute (user_type (type_identifier) @_a (#eq? @_a "testable"))))
  (identifier) @import.source @import.name) @import

; A Package.swift says where the files of a target are, `.target(name: "Shapes", path: "Source")`:
; its module, and the directory from the manifest's own. Which files there are its own,
; `exclude: ["Old"]` and `sources: ["Core"]`, is kept as it is written.
(call_expression
  [
    (prefix_expression target: (simple_identifier) @_f)
    (navigation_expression
      target: (simple_identifier) @_t (#eq? @_t "Target")
      suffix: (navigation_suffix suffix: (simple_identifier) @_f))
  ]
  (call_suffix
    (value_arguments
      (value_argument
        name: (value_argument_label (simple_identifier) @_n (#eq? @_n "name"))
        value: (line_string_literal . (line_str_text) @name.elsewhere .))
      [
        (value_argument
          name: (value_argument_label (simple_identifier) @_p (#eq? @_p "path"))
          value: (line_string_literal . (line_str_text) @name.here .))
        (value_argument
          name: (value_argument_label (simple_identifier) @_l (#any-of? @_l "exclude" "sources")))
          @name.here
      ]))
  (#any-of? @_f "target" "testTarget" "executableTarget" "macro" "plugin"))

; XCTest: a test* method of an XCTestCase subclass.
(class_declaration
  (inheritance_specifier
    inherits_from: (user_type (type_identifier) @_b (#eq? @_b "XCTestCase")))
  body: (class_body
    (function_declaration
      name: (simple_identifier) @name (#match? @name "^test")) @test))

; Swift Testing: @Test func.
(function_declaration
  (modifiers (attribute (user_type (type_identifier) @_a (#eq? @_a "Test"))))
  name: (simple_identifier) @name) @test

; Environment variables: ProcessInfo.processInfo.environment["X"], getenv("X"),
; Vapor's Environment.get("X").
(call_expression
  (navigation_expression
    target: (simple_identifier) @_v (#eq? @_v "Environment")
    suffix: (navigation_suffix suffix: (simple_identifier) @_g (#eq? @_g "get")))
  (call_suffix
    (value_arguments . (value_argument value: (line_string_literal) @literal.env_var))))
(call_expression
  (navigation_expression
    target: (navigation_expression
      suffix: (navigation_suffix suffix: (simple_identifier) @_p (#eq? @_p "processInfo")))
    suffix: (navigation_suffix suffix: (simple_identifier) @_e (#eq? @_e "environment")))
  (call_suffix
    (value_arguments . (value_argument value: (line_string_literal) @literal.env_var))))
(call_expression
  (simple_identifier) @_g (#eq? @_g "getenv")
  (call_suffix
    (value_arguments . (value_argument value: (line_string_literal) @literal.env_var))))

; Routes. Vapor: app.get("health") { req in ... }, or use: show or a closure. A
; path in pieces (`app.get("users", ":id")`) is one path: the first piece here,
; each one after it in the last pattern.
(call_expression
  (navigation_expression
    target: (simple_identifier) @_r (#any-of? @_r "app" "routes" "router")
    suffix: (navigation_suffix
      suffix: (simple_identifier) @route.method
        (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options")))
  (call_suffix
    (value_arguments . [(comment) (multiline_comment)]* . (value_argument !name value: (line_string_literal) @route.path.piece))
    (lambda_literal)) @definition.route
  (#set! route.text "app|routes|router .get .post .put .patch .delete .head .options"))
(call_expression
  (navigation_expression
    target: (simple_identifier) @_r (#any-of? @_r "app" "routes" "router")
    suffix: (navigation_suffix
      suffix: (simple_identifier) @route.method
        (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options")))
  (call_suffix
    (value_arguments
      . [(comment) (multiline_comment)]* . (value_argument !name value: (line_string_literal) @route.path.piece)
      (value_argument
        name: (value_argument_label) @_u (#match? @_u "^use")
        value: [
          (simple_identifier) @route.handler
          (navigation_expression
            suffix: (navigation_suffix suffix: (simple_identifier) @route.handler))
          (lambda_literal)
        ]) .)) @definition.route
  (#set! route.text "app|routes|router .get .post .put .patch .delete .head .options"))
(call_expression
  (navigation_expression
    target: (simple_identifier) @_r (#any-of? @_r "app" "routes" "router")
    suffix: (navigation_suffix
      suffix: (simple_identifier) @route.method
        (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options")))
  (call_suffix
    (value_arguments
      (value_argument !name value: (line_string_literal))
      . [(comment) (multiline_comment)]* . (value_argument !name value: (line_string_literal) @route.path.piece))) @route.part
  (#set! route.text "app|routes|router .get .post .put .patch .delete .head .options"))

; Property reads: `order.total`, `self.total`, `order?.total`, and writes:
; `order.total = 1`. A call of the name is the more specific reference. Which
; initializer `self.init(...)` runs is not known (tags.scm): no read either.
(navigation_expression
  suffix: (navigation_suffix suffix: (simple_identifier) @name (#not-eq? @name "init"))) @reference.read
(assignment
  target: (directly_assignable_expression
    (navigation_expression
      suffix: (navigation_suffix suffix: (simple_identifier) @name)))) @reference.write
; `total = 1`, without `self`: none where a local has the name, nor for `_ = f()`.
(assignment
  target: (directly_assignable_expression
    . (simple_identifier) @name @reference.write @reference.local .)
  (#not-eq? @name "_"))
; A name where a value stands: a property, a constant, a function handed on, the type of
; `Item.top`; `.red` is a member of whatever type is wanted there. None where a parameter
; or a local has the name, nor for what no one declares: `$0`, `_`, an accessor's `newValue`,
; the `error` of a `catch`.
((simple_identifier) @name @reference.read @reference.local
  (#not-any-of? @name "$0" "$1" "$2" "$3" "_" "newValue" "oldValue" "error")
  (#not-has-parent? @name
    navigation_suffix value_argument_label parameter lambda_parameter identifier call_suffix
    constructor_suffix tuple_expression tuple_type_item enum_type_parameters directive
    attribute macro_declaration macro_invocation operator_declaration
    precedence_group_declaration precedence_group_attribute
    deprecated_operator_declaration_body inheritance_constraint equality_constraint
    value_parameter_pack))
((simple_identifier) @name @reference.read @reference.local
  (#eq? @name "error")
  (#not-has-parent? @name navigation_suffix value_argument_label parameter tuple_expression)
  (#not-has-ancestor? @name catch_block))
(tuple_expression value: (simple_identifier) @name @reference.read @reference.local)
; A local of the name is what is called, not a function elsewhere.
(call_expression . (simple_identifier) @reference.local . (call_suffix))
; Arrays and dictionaries are values: writing an element writes the property
; (`self.lines[0] = l`, `o.totals["a", default: 0] += l`, `self.cube[0][1][2] = l`).
; A subscript and a call are one node; only a subscript (`[`) can be assigned.
; The innermost subscript holds the name; past it, only subscripts stand up to
; the assignment's target (one in an index argument is in a `call_suffix`; the
; predicate passes only nestings that close with `[` as it does, so a call
; between, `self.make[0]()[0] = l`, sets what the call returns: a read).
((call_expression
   . (navigation_expression
       suffix: (navigation_suffix suffix: (simple_identifier) @name))
   . (call_suffix (value_arguments "[")) .) @reference.write
  (#has-ancestor-through? @reference.write call_expression directly_assignable_expression))

; `static func == (a: Till, b: Till)`, `prefix func - (a: Till)`: an operator, named by its sign.
(source_file
  (function_declaration "func" . name: _ @name @definition.implicit) @definition.function
  (#match? @name "^[-+*/%=<>!&|^~?]"))
([(class_body (function_declaration "func" . name: _ @name @definition.implicit) @definition.method)
  (enum_class_body
    (function_declaration "func" . name: _ @name @definition.implicit) @definition.method)
  (protocol_body
    (protocol_function_declaration "func" . name: _ @name @definition.implicit) @definition.method)]
  (#match? @name "^[-+*/%=<>!&|^~?]"))
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier . (type_identifier)? @qualifier .)
  body: (class_body
    (function_declaration "func" . name: _ @name @definition.implicit) @definition.method)
  (#match? @name "^[-+*/%=<>!&|^~?]"))
; `func .+ (a: Till, b: Till)`, `func √ (a: Till)`: a dot begins no name either, and beyond ASCII only
; the grammar tells a sign from a letter.
(source_file
  (function_declaration name: (custom_operator) @name @definition.implicit) @definition.function)
([(class_body
    (function_declaration name: (custom_operator) @name @definition.implicit) @definition.method)
  (enum_class_body
    (function_declaration name: (custom_operator) @name @definition.implicit) @definition.method)
  (protocol_body
    (protocol_function_declaration name: (custom_operator) @name @definition.implicit)
    @definition.method)])
(class_declaration
  declaration_kind: "extension"
  name: (user_type . (type_identifier) @qualifier . (type_identifier)? @qualifier .)
  body: (class_body
    (function_declaration name: (custom_operator) @name @definition.implicit) @definition.method))
; `till[0]`, and the end of a till.
(subscript_declaration "subscript" @definition.implicit)
(deinit_declaration "deinit" @definition.implicit)

; What Swift's own library calls on a type that says it has it. `description` the rename knows by
; itself (engine/src/index/mutation_hooks.cpp). Without its `hash(into:)` or `encode(to:)` a type gets
; one from the compiler, and no error tells that it did.
((class_declaration
  (inheritance_specifier inherits_from: (user_type (type_identifier) @_asks .))
  body: (_ (property_declaration
    name: (pattern bound_identifier: (simple_identifier) @definition.implicit))))
  (#any-of? @_asks "CustomDebugStringConvertible" "LocalizedError")
  (#any-of? @definition.implicit
    "debugDescription" "errorDescription" "failureReason" "recoverySuggestion" "helpAnchor"))
((class_declaration
  (inheritance_specifier inherits_from: (user_type (type_identifier) @_asks .))
  body: (_ (function_declaration
    name: (simple_identifier) @definition.implicit "(" . (parameter) @_takes . ")")))
  (#any-of? @_asks "Hashable" "Encodable" "Codable")
  (#any-of? @definition.implicit "hash" "encode")
  (#match? @_takes "^(into\\s[^:]*:\\s*inout\\s+(Swift\\.)?Hasher|to\\s[^:]*:\\s*(any\\s+)?(Swift\\.)?Encoder)$"))

; What `@main` starts a program with: the static `main()` of the type, an `enum` too, `async` or not.
((class_declaration
  (modifiers (attribute (user_type (type_identifier) @_main)))
  body: [
    (class_body (function_declaration
      (modifiers (property_modifier) @_static)
      name: (simple_identifier) @definition.implicit "(" . ")"))
    (enum_class_body (function_declaration
      (modifiers (property_modifier) @_static)
      name: (simple_identifier) @definition.implicit "(" . ")"))
  ])
  (#eq? @_main "main")
  (#eq? @definition.implicit "main")
  (#any-of? @_static "static" "class"))
; That of an `extension` too: whether its type has the `@main`, another file may say.
((class_declaration
  declaration_kind: "extension"
  body: (class_body (function_declaration
    (modifiers (property_modifier) @_static)
    name: (simple_identifier) @definition.implicit "(" . ")")))
  (#eq? @definition.implicit "main")
  (#any-of? @_static "static" "class"))
