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
    (type_item name: (type_identifier) @name) @definition.class]))
; A trait's required methods and associated types; an `extern` block's functions.
(trait_item
  body: (declaration_list [
    (function_signature_item name: (identifier) @name) @definition.method
    (associated_type name: (type_identifier) @name) @definition.type]))
(foreign_mod_item
  body: (declaration_list (function_signature_item name: (identifier) @name) @definition.function))
(enum_variant name: (identifier) @name) @definition.constant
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
(static_item name: (identifier) @name) @definition.constant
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
(extern_crate_declaration name: (identifier) @import.source @import.name !alias) @import
(extern_crate_declaration
  name: (identifier) @import.source
  alias: (identifier) @import.name) @import
(call_expression function: (scoped_identifier name: (identifier) @name)) @reference.call
; `parse::<u32>(text)`, `Vec::<u8>::with_capacity(8)`, `iter.collect::<Vec<_>>()`.
(call_expression
  function: (generic_function
    function: [
      (identifier) @name
      (scoped_identifier name: (identifier) @name)
      (field_expression field: (field_identifier) @name)])) @reference.call
(macro_invocation macro: (scoped_identifier name: (identifier) @name)) @reference.call
(struct_expression name: (type_identifier) @name) @reference.instantiate
(attribute_item (attribute (identifier) @name)) @reference.decorate
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type

; #[test] fn x() and the conventional `mod tests`.
((attribute_item (attribute (identifier) @_t (#eq? @_t "test")))
  .
  (function_item name: (identifier) @name) @test)
((mod_item name: (identifier) @name) @test.suite (#eq? @name "tests"))

; More test attributes: #[tokio::test], #[async_std::test], #[rstest], #[bench].
((attribute_item (attribute (scoped_identifier name: (identifier) @_t (#eq? @_t "test"))))
  .
  (function_item name: (identifier) @name) @test)
((attribute_item (attribute (identifier) @_t (#any-of? @_t "rstest" "bench")))
  .
  (function_item name: (identifier) @name) @test)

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
; Actix, Rocket: #[get("/users/{id}")] or #[actix_web::get(...)] on a function;
; Actix's .route("/x", web::get().to(show)), web::resource("/x").route(web::get().to(show)).
((attribute_item
  (attribute
    [
      (identifier) @route.method
      (scoped_identifier name: (identifier) @route.method)
    ] (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
    arguments: (token_tree . [(line_comment) (block_comment)]* . (string_literal) @route.path))) @definition.route
  . (attribute_item)* . (function_item) @route.handler
  (#set! route.text "[get|[post|[put|[patch|[delete|[head|[options|[any|:get|:post|:put|:patch|:delete|:head|:options|:any (\"/"))
; Actix: #[route("/x", method = "GET", method = "HEAD")]: each `method` is one.
((attribute_item
  (attribute
    [
      (identifier) @_r
      (scoped_identifier name: (identifier) @_r)
    ] (#eq? @_r "route")
    arguments: (token_tree . [(line_comment) (block_comment)]* . (string_literal) @route.path))) @definition.route
  . (attribute_item)* . (function_item) @route.handler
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
