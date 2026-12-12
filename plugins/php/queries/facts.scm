; Extraction facts for PHP, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; require 'lib/x.php'. `require __DIR__ . '/x.php'` is left out: its spec
; starts with "/", which resolution reads as the workspace root, not the
; requiring file's directory.
([
  (require_expression (string (string_content) @import.source))
  (require_once_expression (string (string_content) @import.source))
  (include_expression (string (string_content) @import.source))
  (include_once_expression (string (string_content) @import.source))
]) @import

; use Shop\Money\Amount; — a class the autoloader finds, not a file. Each
; clause is its own import (`use A, B;`); `use X\Route as R;` binds R; a bare
; `use Foo;` is a global class (composer's "" prefix may map it). Left out:
; `use function` / `use const` (PSR-4 autoloads classes only) and a group,
; `use A\{B, C}`, whose clause does not spell its prefix (names stay unbound).
(namespace_use_declaration
  (namespace_use_clause
    !type . (qualified_name (name) @import.name .) @import.source .) @import)
(namespace_use_declaration
  (namespace_use_clause
    !type . [(name) (qualified_name)] @import.source
    alias: (name) @import.name) @import)
(namespace_use_declaration
  (namespace_use_clause !type . (name) @import.source @import.name .) @import)

; PHPUnit naming: a test* method of a *Test class.
(class_declaration
  name: (name) @_c (#match? @_c "Test$")
  body: (declaration_list
    (method_declaration name: (name) @name (#match? @name "^test")) @test))

; Routes. Laravel: Route::get('/users/{id}', ...); Symfony: #[Route('/users')].
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_v (#any-of? @_v "get" "post" "put" "patch" "delete" "any")
  arguments: (arguments . (argument (string) @literal.route)))
; Route::match(['get', 'post'], '/users', ...): the path is the second argument.
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "match")
  arguments: (arguments . (argument) . (argument (string) @literal.route)))
(attribute
  [(name) @_a (qualified_name (name) @_a .)] (#eq? @_a "Route")
  parameters: (arguments . (argument (string) @literal.route)))

; Environment variables: getenv('X'), env('X') (Laravel), $_ENV['X'].
(function_call_expression
  function: (name) @_g (#any-of? @_g "getenv" "env")
  arguments: (arguments . (argument (string) @literal.env_var)))
(subscript_expression
  (variable_name (name) @_v (#eq? @_v "_ENV"))
  (string) @literal.env_var)
