; Extraction facts for Rust, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(mod_item body: (declaration_list (function_item name: (identifier) @name) @definition.function))
(impl_item
  type: [(type_identifier) @qualifier (generic_type type: (type_identifier) @qualifier)]
  body: (declaration_list (function_item name: (identifier) @name) @definition.method))
(const_item name: (identifier) @name) @definition.constant
(static_item name: (identifier) @name) @definition.constant
(field_declaration name: (field_identifier) @name) @definition.field
(use_declaration argument: (_) @import.source) @import
(use_declaration argument: (identifier) @import.name) @import
(use_declaration argument: (scoped_identifier name: (identifier) @import.name)) @import
(use_declaration argument: (use_as_clause alias: (identifier) @import.name)) @import
(use_declaration argument: (scoped_use_list list: (use_list (identifier) @import.name))) @import
(use_declaration
  argument: (scoped_use_list list: (use_list (scoped_identifier name: (identifier) @import.name)))) @import
(call_expression function: (scoped_identifier name: (identifier) @name)) @reference.call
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

; Routes. Axum: Router::new().route("/users/:id", get(show)); Actix:
; #[get("/users/{id}")], web::resource("/x"), web::scope("/api").
(call_expression
  function: (field_expression
    field: (field_identifier) @_r (#any-of? @_r "route" "nest" "route_service" "nest_service"))
  arguments: (arguments . (string_literal) @literal.route (#match? @literal.route "^\"/")))
(attribute_item
  (attribute
    (identifier) @_m (#any-of? @_m "get" "post" "put" "patch" "delete" "head" "route")
    arguments: (token_tree . (string_literal) @literal.route)))
(call_expression
  function: (scoped_identifier
    path: (identifier) @_w (#eq? @_w "web")
    name: (identifier) @_r (#any-of? @_r "resource" "scope"))
  arguments: (arguments . (string_literal) @literal.route))

; Environment variables: std::env::var("X"), env::var("X"), env!("X").
(call_expression
  function: (scoped_identifier
    path: (_) @_p (#any-of? @_p "env" "std::env")
    name: (identifier) @_v (#any-of? @_v "var" "var_os"))
  arguments: (arguments . (string_literal) @literal.env_var))
(macro_invocation
  macro: (identifier) @_m (#any-of? @_m "env" "option_env")
  (token_tree . (string_literal) @literal.env_var))
