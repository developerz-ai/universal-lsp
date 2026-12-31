; Extraction facts for Kotlin, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(package_header (identifier) @file.package)
; `@file:JvmName("Util")`: Java calls the file's functions `Util.run()`.
(file_annotation
  (constructor_invocation
    (user_type (type_identifier) @_j (#eq? @_j "JvmName"))
    (value_arguments (value_argument (string_literal (string_content) @file.class)))))
; `@JvmName("other") fun run()`, `@get:JvmName("size") val length`: the name Java calls it by.
(function_declaration
  (modifiers (annotation (constructor_invocation
    (user_type (type_identifier) @_j (#eq? @_j "JvmName"))
    (value_arguments (value_argument (string_literal (string_content) @name.elsewhere))))))
  (simple_identifier) @name.here)
(property_declaration
  (modifiers (annotation (constructor_invocation
    (user_type (type_identifier) @_j (#eq? @_j "JvmName"))
    (value_arguments (value_argument (string_literal (string_content) @name.elsewhere))))))
  (variable_declaration (simple_identifier) @name.here))
(class_parameter
  (modifiers (annotation (constructor_invocation
    (user_type (type_identifier) @_j (#eq? @_j "JvmName"))
    (value_arguments (value_argument (string_literal (string_content) @name.elsewhere))))))
  (simple_identifier) @name.here)

; import kotlin.test.Test binds Test, `import a.b.C as D` binds D, and
; `import a.b.*` binds nothing by name.
(import_header (identifier) @import.source) @import
(import_header (identifier (simple_identifier) @import.name .) .) @import
(import_header (identifier) (import_alias (type_identifier) @import.name)) @import
(import_header (identifier) (wildcard_import) @import.wildcard) @import

; JUnit / kotlin.test: an annotated function is a test.
(function_declaration
  (modifiers
    (annotation (user_type (type_identifier) @_a (#any-of? @_a "Test" "ParameterizedTest"))))
  (simple_identifier) @name) @test

; Environment variables: System.getenv("X").
(call_expression
  (navigation_expression
    (simple_identifier) @_s (#eq? @_s "System")
    (navigation_suffix (simple_identifier) @_g (#eq? @_g "getenv")))
  (call_suffix
    (value_arguments . (value_argument (string_literal) @literal.env_var))))

; SQL table names: JPA @Table(name = "users"); Exposed object Users : Table("users").
(annotation
  (constructor_invocation
    (user_type (type_identifier) @_t (#eq? @_t "Table"))
    (value_arguments
      (value_argument
        . (simple_identifier) @_k (#eq? @_k "name")
        . (string_literal) @literal.sql_table))))
(object_declaration
  (delegation_specifier
    (constructor_invocation
      (user_type
        (type_identifier) @_b
          (#any-of? @_b "Table" "IdTable" "IntIdTable" "LongIdTable" "UUIDTable"))
      (value_arguments . (value_argument . (string_literal) @literal.sql_table)))))

; `fun Store.twice()` at the top of a file is called on a Store: its receiver
; owns it, as `Store.twice` (the same node tags.scm names `twice`: one definition),
; and the resolver puts it in Store's member table. Still a function, which
; another extension calls bare. Of `List<Id>` the receiver is List, of `Outer.Tok` the whole.
; Left as they are: one of a type parameter (`fun <T> T.same()`), which any value has, and one of a
; function type.
((source_file
  (function_declaration
    receiver: (receiver_type [
      (user_type) @qualifier.absolute @receiver
      (nullable_type (user_type) @qualifier.absolute @receiver)])
    . (simple_identifier) @name) @definition.function)
  (#strip! @qualifier.absolute "<[\\s\\S]*$"))
((source_file
  (property_declaration
    receiver: (receiver_type [
      (user_type) @qualifier.absolute @receiver
      (nullable_type (user_type) @qualifier.absolute @receiver)])
    . (variable_declaration . (simple_identifier) @name)) @definition.variable)
  (#strip! @qualifier.absolute "<[\\s\\S]*$"))
; One written in a class, `companion object { fun String.toUrl() }`, stays that class's.
(class_body
  (function_declaration
    receiver: (receiver_type [
      (user_type) @receiver
      (nullable_type (user_type) @receiver)])
    . (simple_identifier) @name) @definition.method)
(class_body
  (property_declaration
    receiver: (receiver_type [
      (user_type) @receiver
      (nullable_type (user_type) @receiver)])
    . (variable_declaration . (simple_identifier) @name)) @definition.field)

; What a bare name is called on: a lambda may run on an object of its own, `routing { get("/") }`,
; and so do the body of an object with no name, a function with a receiver and its accessors.
(call_expression
  [
    (simple_identifier) @scope.receiver.callee
    (navigation_expression (navigation_suffix (simple_identifier) @scope.receiver.callee) .)
  ]
  (call_suffix (annotated_lambda (lambda_literal) @scope.receiver)))
(object_literal
  (delegation_specifier [
    (user_type) @scope.receiver.type
    (constructor_invocation (user_type) @scope.receiver.type)
    (explicit_delegation . (user_type) @scope.receiver.type)])
  (class_body) @scope.receiver)
((function_declaration
  receiver: (receiver_type [
    (user_type) @scope.receiver.type
    (nullable_type (user_type) @scope.receiver.type)])) @scope.receiver
  (#not-has-parent? @scope.receiver source_file))
((property_declaration
  receiver: (receiver_type [
    (user_type) @scope.receiver.type
    (nullable_type (user_type) @scope.receiver.type)])) @scope.receiver
  (#not-has-parent? @scope.receiver source_file))
(anonymous_function
  (type_identifier) @scope.receiver.type . (type_arguments)? . (function_value_parameters)) @scope.receiver

; Routes. Spring: @GetMapping("/users/{id}") on a method of a class, after its
; class's @RequestMapping.
(class_body
  (function_declaration
    (modifiers
      (annotation
        [
          (constructor_invocation (user_type (type_identifier) @route.method))
          (user_type (type_identifier) @route.method)
        ]
          (#any-of? @route.method "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping" "RequestMapping")) @definition.route)) @route.handler
  (#set! route.text "GetMapping|PostMapping|PutMapping|PatchMapping|DeleteMapping|RequestMapping"))
(annotation
  (constructor_invocation
    (user_type (type_identifier) @_a (#any-of? @_a "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping" "RequestMapping"))
    (value_arguments
      (value_argument
        . [
          (string_literal) @route.path
          (collection_literal (string_literal) @route.path)
        ])))) @route.part
(annotation
  (constructor_invocation
    (user_type (type_identifier) @_a (#any-of? @_a "GetMapping" "PostMapping" "PutMapping" "PatchMapping" "DeleteMapping" "RequestMapping"))
    (value_arguments
      (value_argument
        . (simple_identifier) @_k (#any-of? @_k "value" "path")
        . [
          (string_literal) @route.path
          (collection_literal (string_literal) @route.path)
        ])))) @route.part
(annotation
  (constructor_invocation
    (user_type (type_identifier) @_a (#any-of? @_a "RequestMapping"))
    (value_arguments
      (value_argument
        . (simple_identifier) @_k (#eq? @_k "method")
        . [
          (navigation_expression (navigation_suffix (simple_identifier) @route.method))
          (simple_identifier) @route.method ; `POST`, imported by name
          (collection_literal
            [
              (navigation_expression (navigation_suffix (simple_identifier) @route.method))
              (simple_identifier) @route.method
            ])
        ])))) @route.part
; JAX-RS: @GET @Path("/{id}") on a method, @Path("/users") on its class.
(class_body
  (function_declaration
    (modifiers
      (annotation
        (user_type
          (type_identifier) @route.method (#any-of? @route.method "GET" "POST" "PUT" "PATCH" "DELETE" "HEAD" "OPTIONS")))) @definition.route)
    @route.handler
  (#set! route.text "@GET|@POST|@PUT|@PATCH|@DELETE|@HEAD|@OPTIONS"))
(function_declaration
  (modifiers
    (annotation
      (constructor_invocation
        (user_type (type_identifier) @_a (#eq? @_a "Path"))
        (value_arguments (value_argument . (string_literal) @route.path))))) @route.part)
(class_declaration
  (modifiers
    (annotation
      (constructor_invocation
        (user_type (type_identifier) @_a (#any-of? @_a "RequestMapping" "Path"))
        (value_arguments
      (value_argument
        . [
          (string_literal) @route.path
          (collection_literal (string_literal) @route.path)
        ])))))) @route.prefix
(class_declaration
  (modifiers
    (annotation
      (constructor_invocation
        (user_type (type_identifier) @_a (#any-of? @_a "RequestMapping" "Path"))
        (value_arguments
      (value_argument
        . (simple_identifier) @_k (#any-of? @_k "value" "path")
        . [
          (string_literal) @route.path
          (collection_literal (string_literal) @route.path)
        ])))))) @route.prefix
; Ktor: get("/users/{id}") { ... }, and get { ... } in a route("/users") { ... };
; a path with no slash (`get("users")`) is under the route around it too.
(call_expression
  (simple_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options")
  (call_suffix
    (value_arguments . [(line_comment) (multiline_comment)]* . (value_argument . (string_literal) @route.path))
    (annotated_lambda)) @definition.route
  (#set! route.text "!get|!post|!put|!patch|!delete|!head|!options (\" {"))
(call_expression
  (simple_identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options")
  (call_suffix . (annotated_lambda)) @definition.route
  (#set! route.text "!get|!post|!put|!patch|!delete|!head|!options (\"/ {"))
(call_expression
  (simple_identifier) @_r (#eq? @_r "route")
  (call_suffix
    (value_arguments . [(line_comment) (multiline_comment)]* . (value_argument . (string_literal) @route.path))
    (annotated_lambda)) @route.prefix)

; Property reads: `order.total`, `this.total`, `order?.total`, `Color.RED`. A
; call or a write of the name is the more specific reference (vocabulary.cpp).
(navigation_expression (navigation_suffix (simple_identifier) @name)) @reference.read
; `count = 2`, `order.count += 2`, `count++`: written; an element's property is read
; (`counts[0] = 2`). None where a local has the name, nor for an accessor's `field`.
(assignment
  (directly_assignable_expression
    . (simple_identifier) @name @reference.write @reference.local .)
  (#not-eq? @name "field"))
(assignment
  (directly_assignable_expression (navigation_suffix (simple_identifier) @name) .)) @reference.write
(assignment
  (directly_assignable_expression
    (navigation_suffix (simple_identifier) @name) . (indexing_suffix))) @reference.read
(postfix_expression
  . (simple_identifier) @name @reference.write @reference.local . ["++" "--"]
  (#not-eq? @name "field"))
(prefix_expression
  ["++" "--"] . (simple_identifier) @name @reference.write @reference.local
  (#not-eq? @name "field"))
; A name where a value stands: a property, a constant, an object, the class of
; `Color.RED`. None where a parameter or a local has the name, nor for `it` and an
; accessor's `field`, which no one declares.
((simple_identifier) @name @reference.read @reference.local
  (#not-any-of? @name "it" "field")
  (#not-has-parent? @name identifier value_argument infix_expression navigation_suffix))
((interpolated_identifier) @name @reference.read @reference.local ; `"$LIMIT"`
  (#not-any-of? @name "it" "field"))
; `f(LIMIT)`, `f(limit = LIMIT)`: a named argument's name is the callee's.
(value_argument . (simple_identifier) @name @reference.read @reference.local .)
(value_argument (_) . (simple_identifier) @name @reference.read @reference.local .)
; `a to b` calls `to`.
(infix_expression . (simple_identifier) @name @reference.read @reference.local)
((infix_expression (_) . (simple_identifier) @name . (_)) @reference.call
  (#set! reference.receiver "?infix"))
(infix_expression (_) . (_) . (simple_identifier) @name @reference.read @reference.local .)
; A local of the name is what is called, not a function elsewhere.
(call_expression . (simple_identifier) @reference.local)

; `operator fun get(i: Int)`: `till[0]` runs it.
((function_declaration
  (modifiers (function_modifier) @_operator)
  (simple_identifier) @definition.implicit)
  (#eq? @_operator "operator"))

; What starts a program: a `main` outside every class that takes nothing, an `Array<String>` or
; `vararg args: String` and says no type but `Unit`, `suspend` or not; and one that is Java's
; `static main`, which takes and gives the same.
(source_file
  (function_declaration "fun" . (simple_identifier) @definition.implicit .
    (function_value_parameters) @_takes . (user_type)? @_gives . (function_body))
  (#eq? @definition.implicit "main")
  (#any-of? @_gives "Unit" "kotlin.Unit")
  (#match? @_takes "^\\(\\s*(\\w+\\s*:\\s*([\\w.]+\\.)?Array\\s*<\\s*(out\\s+)?([\\w.]+\\.)?String\\s*>[^,]*,?|vararg\\s+\\w+\\s*:\\s*([\\w.]+\\.)?String,?)?\\s*\\)$"))
((function_declaration
  (modifiers (annotation (user_type (type_identifier) @_static)))
  "fun" . (simple_identifier) @definition.implicit . (function_value_parameters) @_takes
  . (user_type)? @_gives . (function_body))
  (#eq? @_static "JvmStatic")
  (#eq? @definition.implicit "main")
  (#any-of? @_gives "Unit" "kotlin.Unit")
  (#match? @_takes "^\\(\\s*(\\w+\\s*:\\s*([\\w.]+\\.)?Array\\s*<\\s*(out\\s+)?([\\w.]+\\.)?String\\s*>[^,]*,?|vararg\\s+\\w+\\s*:\\s*([\\w.]+\\.)?String,?)?\\s*\\)$"))
