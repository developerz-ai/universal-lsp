; Extraction facts for Rust, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(mod_item body: (declaration_list (function_item name: (identifier) @name) @definition.function))
; What an impl block declares is the type's: `impl Pair<T>`, `impl Area for
; shapes::Shape` (the path as written, which is the type's qualified name when
; the type is in this file).
(impl_item
  type: [
    (type_identifier) @qualifier
    (scoped_type_identifier) @qualifier
    (generic_type type: [(type_identifier) (scoped_type_identifier)] @qualifier)]
  body: (declaration_list [
    (function_item name: (identifier) @name) @definition.method
    (const_item name: (identifier) @name) @definition.constant
    (type_item name: (type_identifier) @name) @definition.type]))
; A trait's required methods and associated types; an `extern` block's functions.
(trait_item
  body: (declaration_list [
    (function_signature_item name: (identifier) @name) @definition.method
    (associated_type name: (type_identifier) @name) @definition.type]))
(foreign_mod_item
  body: (declaration_list (function_signature_item name: (identifier) @name) @definition.function))
(enum_variant name: (identifier) @name) @definition.enum_member
; `impl Area for Shape`: Shape is the one that implements. `trait Solid: Area`.
(impl_item
  trait: [
    (type_identifier) @name
    (scoped_type_identifier name: (type_identifier) @name)
    (generic_type type: [
      (type_identifier) @name
      (scoped_type_identifier name: (type_identifier) @name)])]
  type: [
    (type_identifier) @qualifier
    (scoped_type_identifier) @qualifier
    (generic_type type: [(type_identifier) (scoped_type_identifier)] @qualifier)]) @reference.inherit
(trait_item
  bounds: (trait_bounds [
    (type_identifier) @name
    (scoped_type_identifier name: (type_identifier) @name)
    (generic_type type: (type_identifier) @name)])) @reference.inherit
(const_item name: (identifier) @name) @definition.constant
(static_item "static" . name: (identifier) @name) @definition.constant
(static_item (mutable_specifier) . name: (identifier) @name) @definition.variable
(field_declaration name: (field_identifier) @name) @definition.field
(use_declaration argument: (_) @import.source) @import
; `pub use a::B;`: what the module shows of another. `pub(self)` is private, and
; `pub(super)` or `pub(in path)` shows it to some modules alone: no re-export, so
; a path from outside never gets a certain answer through it. Which visibility
; restricts is read from its syntax, comments left out (extract/rust_attributes.cpp).
(use_declaration (visibility_modifier) argument: (_) @import.source) @import.reexport
(use_declaration argument: (identifier) @import.name) @import
(use_declaration argument: (scoped_identifier name: (identifier) @import.name)) @import
(use_declaration argument: (use_as_clause alias: (identifier) @import.name)) @import
(use_declaration argument: (scoped_use_list list: (use_list (identifier) @import.name))) @import
(use_declaration
  argument: (scoped_use_list list: (use_list (scoped_identifier name: (identifier) @import.name)))) @import
; `use a::{B as C}`, and one more level of braces: `use a::{b::{C, D as E}}`.
(use_declaration
  argument: (scoped_use_list list: (use_list (use_as_clause alias: (identifier) @import.name)))) @import
(use_declaration
  argument: (scoped_use_list
    list: (use_list
      (scoped_use_list
        list: (use_list [
          (identifier) @import.name
          (scoped_identifier name: (identifier) @import.name)
          (use_as_clause alias: (identifier) @import.name)]))))) @import
; `use crate::{a::B, {C, D}}`: braces that add no path.
(use_declaration
  argument: (scoped_use_list
    list: (use_list
      (use_list [
        (identifier) @import.name
        (scoped_identifier name: (identifier) @import.name)
        (use_as_clause alias: (identifier) @import.name)])))) @import
(use_declaration
  argument: (use_list [
    (identifier) @import.name
    (scoped_identifier name: (identifier) @import.name)
    (use_as_clause alias: (identifier) @import.name)])) @import
; `use std::collections::{self, HashMap}` binds `collections` too, also one
; level of braces down.
(use_declaration
  argument: (scoped_use_list
    path: [(identifier) @import.name (scoped_identifier name: (identifier) @import.name)]
    list: (use_list (self)))) @import
(use_declaration
  argument: (scoped_use_list
    list: (use_list
      (scoped_use_list
        path: [(identifier) @import.name (scoped_identifier name: (identifier) @import.name)]
        list: (use_list (self)))))) @import
; `@import.project`: at the root of a crate it holds in all of it, and it names a crate,
; whatever module is called that.
(extern_crate_declaration
  name: (identifier) @import.source @import.name !alias) @import @import.project
(extern_crate_declaration
  name: (identifier) @import.source
  alias: (identifier) @import.name) @import @import.project
; `pub extern crate grep_cli as cli;`: what it names is reached through this crate.
(extern_crate_declaration (visibility_modifier) name: (identifier) @import.source) @import.reexport
(call_expression function: (scoped_identifier name: (identifier) @name)) @reference.call
; `let parse = |x| x; parse(1)` calls no `parse` of the module.
(call_expression function: (identifier) @reference.local)
; `parse::<u32>(text)`, `Vec::<u8>::with_capacity(8)`, `iter.collect::<Vec<_>>()`.
(call_expression
  function: (generic_function
    function: [
      (identifier) @name
      (scoped_identifier name: (identifier) @name)
      (field_expression field: (field_identifier) @name)])) @reference.call
; `Vec::<u8>::new()`, `<Shape>::new()`: whose it is. `<Shape as Area>::area(&s)` is the one that
; the trait declares, as `Area::area(&s)` is, whatever `area` the type has of its own.
(call_expression
  function: (scoped_identifier
    path: [
      (generic_type type: [(type_identifier) (scoped_type_identifier)] @qualifier)
      (bracketed_type [
        (type_identifier) @qualifier
        (scoped_type_identifier) @qualifier
        (generic_type type: [(type_identifier) (scoped_type_identifier)] @qualifier)
        (qualified_type alias: [
          (type_identifier) @qualifier
          (scoped_type_identifier) @qualifier
          (generic_type type: [(type_identifier) (scoped_type_identifier)] @qualifier)])])]
    name: (identifier) @name)) @reference.call
; A macro's name is never a function's: `debug!()` beside `fn debug()`.
(macro_invocation macro: [
  (identifier) @name
  (scoped_identifier name: (identifier) @name)]) @reference.macro
; What a macro is given, and what a `macro_rules!` writes, are tokens: `assert_eq!(a(), B)`.
(macro_invocation (token_tree) @reference.tokens)
(macro_rule right: (token_tree) @reference.tokens)
(attribute arguments: (token_tree) @reference.tokens)
(attribute_item (attribute (identifier) @name)) @reference.decorate
(attribute_item (attribute (scoped_identifier name: (identifier) @name))) @reference.decorate
(type_identifier) @name @reference.type

; A value by its name: a constant, a static, a function, a variant a `use` shows. What a
; parameter, a `let` or a pattern binds is no use (locals.scm); a capital in a pattern is one.
((_expression/identifier) @name @reference.read (#is-not? local))
((_pattern/identifier) @name @reference.read (#match? @name "^[A-Z]") (#is-not? local))
(generic_function function: (identifier) @name) @reference.read ; `iter.map(parse::<u8>)`
(tuple_struct_pattern type: [
  (identifier) @name
  (generic_type type: [
    (type_identifier) @name
    (scoped_type_identifier name: (type_identifier) @name)])]) @reference.read
(range_pattern (identifier) @name) @reference.read
; `Color::Red`, `limits::MAX`, `Self::parse`, in a pattern too: the value, and a capital
; before it as the type it is (extract/rust_path_refs.hpp).
(scoped_identifier) @reference.path
; `Shape` of `Shape::Error`. `Self` is the type around it.
((scoped_type_identifier path: (identifier) @name) @reference.type
  (#match? @name "^[A-Z]") (#not-eq? @name "Self"))

; Assignments. Of a local, no use: `let mut total = 0; total += 1;`.
(assignment_expression left: (identifier) @name) @reference.write
(assignment_expression left: (identifier) @reference.local)
(compound_assignment_expr left: (identifier) @name) @reference.write
(compound_assignment_expr left: (identifier) @reference.local)
(assignment_expression left: (scoped_identifier name: (identifier) @name)) @reference.write
(compound_assignment_expr left: (scoped_identifier name: (identifier) @name)) @reference.write

; Fields: read, assigned, set by a literal, taken apart by a pattern. The type a literal
; or a pattern names is whose field it is, a variant's too.
(field_expression field: (field_identifier) @name) @reference.read
(assignment_expression
  left: (field_expression field: (field_identifier) @name)) @reference.write
(compound_assignment_expr
  left: (field_expression field: (field_identifier) @name)) @reference.write
(struct_expression name: [
  (type_identifier) @name
  (scoped_type_identifier name: (type_identifier) @name)
  (generic_type_with_turbofish type: [
    (type_identifier) @name
    (scoped_type_identifier name: (type_identifier) @name)])]) @reference.instantiate
(struct_expression
  name: [
    (type_identifier) @qualifier
    (scoped_type_identifier) @qualifier
    (generic_type_with_turbofish type: [(type_identifier) (scoped_type_identifier)] @qualifier)]
  body: (field_initializer_list
    (field_initializer field: (field_identifier) @name))) @reference.write
; `Config { limit }` sets the field, and reads the variable of its name.
(struct_expression
  name: [
    (type_identifier) @qualifier
    (scoped_type_identifier) @qualifier
    (generic_type_with_turbofish type: [(type_identifier) (scoped_type_identifier)] @qualifier)]
  body: (field_initializer_list
    (shorthand_field_initializer (identifier) @name))) @reference.write.also
((shorthand_field_initializer (identifier) @name) @reference.read (#is-not? local))
(struct_pattern
  type: [(type_identifier) (scoped_type_identifier)] @qualifier
  (field_pattern name: [
    (field_identifier) @name
    (shorthand_field_identifier) @name])) @reference.read

; #[test] fn x(), #[tokio::test], #[rstest], #[bench], and the conventional `mod tests`. Other
; attributes and comments may stand between, up to five: #[tokio::test] #[serial] // one port, then
; async fn x(). With `(attribute_item)*` each attribute of a long run would begin a match that stays
; open to its end, whatever its name is.
((attribute_item (attribute [
    (identifier) @_t
    (scoped_identifier name: (identifier) @_t)
  ]))
  . [(attribute_item) (line_comment) (block_comment)]? . [(attribute_item) (line_comment) (block_comment)]?
  . [(attribute_item) (line_comment) (block_comment)]? . [(attribute_item) (line_comment) (block_comment)]?
  . [(attribute_item) (line_comment) (block_comment)]? . (function_item name: (identifier) @name) @test
  (#any-of? @_t "test" "rstest" "bench"))
((mod_item name: (identifier) @name) @test.suite (#eq? @name "tests"))

; Environment variables: std::env::var("X"), env::var("X"), env!("X").
(call_expression
  function: (scoped_identifier
    path: (_) @_p (#any-of? @_p "env" "std::env")
    name: (identifier) @_v (#any-of? @_v "var" "var_os"))
  arguments: (arguments . (string_literal) @literal.env_var))
(macro_invocation
  macro: (identifier) @_m (#any-of? @_m "env" "option_env")
  (token_tree . (string_literal) @literal.env_var))

; Routes. Axum: .route("/users/:id", get(show).post(update)), a route for each
; link of the chain, eight at most; a function that returns a router and is
; nested in this file has the path of its nest().
(call_expression
  function: (field_expression field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression
      function: [
        (identifier) @route.method
        (scoped_identifier name: (identifier) @route.method)
        (field_expression value: (call_expression) field: (field_identifier) @route.method)
      ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))
  (#set! route.text "route (\"/"))
(call_expression
  function: (field_expression field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression function: (field_expression value: (call_expression
      function: [
        (identifier) @route.method
        (scoped_identifier name: (identifier) @route.method)
        (field_expression value: (call_expression) field: (field_identifier) @route.method)
      ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))))
  (#set! route.text "route (\"/"))
(call_expression
  function: (field_expression field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression
      function: [
        (identifier) @route.method
        (scoped_identifier name: (identifier) @route.method)
        (field_expression value: (call_expression) field: (field_identifier) @route.method)
      ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))))))
  (#set! route.text "route (\"/"))
(call_expression
  function: (field_expression field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression
      function: [
        (identifier) @route.method
        (scoped_identifier name: (identifier) @route.method)
        (field_expression value: (call_expression) field: (field_identifier) @route.method)
      ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))))))))
  (#set! route.text "route (\"/"))
(call_expression
  function: (field_expression field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression
      function: [
        (identifier) @route.method
        (scoped_identifier name: (identifier) @route.method)
        (field_expression value: (call_expression) field: (field_identifier) @route.method)
      ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))))))))))
  (#set! route.text "route (\"/"))
(call_expression
  function: (field_expression field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression
      function: [
        (identifier) @route.method
        (scoped_identifier name: (identifier) @route.method)
        (field_expression value: (call_expression) field: (field_identifier) @route.method)
      ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))))))))))))
  (#set! route.text "route (\"/"))
(call_expression
  function: (field_expression field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression
      function: [
        (identifier) @route.method
        (scoped_identifier name: (identifier) @route.method)
        (field_expression value: (call_expression) field: (field_identifier) @route.method)
      ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))))))))))))))
  (#set! route.text "route (\"/"))
(call_expression
  function: (field_expression field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression function: (field_expression value: (call_expression
      function: [
        (identifier) @route.method
        (scoped_identifier name: (identifier) @route.method)
        (field_expression value: (call_expression) field: (field_identifier) @route.method)
      ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))))))))))))))))
  (#set! route.text "route (\"/"))
(call_expression
  function: (field_expression field: (field_identifier) @_n (#eq? @_n "nest"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression function: (identifier) @route.mounts))) @route.prefix
; Actix, Rocket: #[get("/users/{id}")] or #[actix_web::get(...)] on a function, with up to seven
; other attributes and comments between them (not `*`: see #[test] above);
; Actix's .route("/x", web::get().to(show)), web::resource("/x").route(web::get().to(show)).
((attribute_item
  (attribute
    [
      (identifier) @route.method
      (scoped_identifier name: (identifier) @route.method)
    ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
    arguments: (token_tree . [(line_comment) (block_comment)]* . (string_literal) @route.path))) @definition.route
  . [(attribute_item) (line_comment) (block_comment)]? . [(attribute_item) (line_comment) (block_comment)]?
  . [(attribute_item) (line_comment) (block_comment)]? . [(attribute_item) (line_comment) (block_comment)]?
  . [(attribute_item) (line_comment) (block_comment)]? . [(attribute_item) (line_comment) (block_comment)]?
  . [(attribute_item) (line_comment) (block_comment)]? . (function_item) @route.handler
  (#set! route.text "[get|[post|[put|[patch|[delete|[head|[options|[any|:get|:post|:put|:patch|:delete|:head|:options|:any (\"/"))
; Actix: #[route("/x", method = "GET", method = "HEAD")]: each `method` is one.
((attribute_item
  (attribute
    [
      (identifier) @_r
      (scoped_identifier name: (identifier) @_r)
    ] (#eq? @_r "route")
    arguments: (token_tree . [(line_comment) (block_comment)]* . (string_literal) @route.path))) @definition.route
  . [(attribute_item) (line_comment) (block_comment)]? . [(attribute_item) (line_comment) (block_comment)]?
  . [(attribute_item) (line_comment) (block_comment)]? . [(attribute_item) (line_comment) (block_comment)]?
  . [(attribute_item) (line_comment) (block_comment)]? . [(attribute_item) (line_comment) (block_comment)]?
  . [(attribute_item) (line_comment) (block_comment)]? . (function_item) @route.handler
  (#set! route.text "[route|:route (\"/"))
(attribute_item
  (attribute
    [
      (identifier) @_r
      (scoped_identifier name: (identifier) @_r)
    ] (#eq? @_r "route")
    arguments: (token_tree
      (identifier) @_k (#eq? @_k "method")
      . [(line_comment) (block_comment)]* . "="
      . [(line_comment) (block_comment)]* . (string_literal) @route.method))) @route.part
(call_expression
  function: (field_expression field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (string_literal) @route.path
    . [(line_comment) (block_comment)]* . (call_expression
      function: (field_expression
        value: (call_expression
          function: (scoped_identifier name: (identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")))
        field: (field_identifier) @_to (#eq? @_to "to"))
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))
  (#set! route.text "route (\"/"))
(call_expression
  function: (field_expression
    value: (call_expression
      function: (scoped_identifier name: (identifier) @_res (#eq? @_res "resource"))
      arguments: (arguments . [(line_comment) (block_comment)]* . (string_literal) @route.path))
    field: (field_identifier) @_r (#eq? @_r "route"))
  arguments: (arguments
    . [(line_comment) (block_comment)]* . (call_expression
      function: (field_expression
        value: (call_expression
          function: (scoped_identifier name: (identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")))
        field: (field_identifier) @_to (#eq? @_to "to"))
      arguments: (arguments [
            (identifier) @route.handler
            (scoped_identifier name: (identifier) @route.handler)
            (closure_expression)
          ]) @definition.route))
  (#set! route.text "resource (\""))

; "A crate that contains a `main` function can be compiled to an executable": the one of its root,
; which "must take no arguments", `pub` or not. Which file is a crate's root no file says: the `main()`
; of a module, for the program to call, is taken for one as well (docs/analysis/known-limits.md).
(source_file
  (function_item
    "fn" . name: (identifier) @definition.implicit . parameters: (parameters "(" . ")"))
  (#eq? @definition.implicit "main"))
