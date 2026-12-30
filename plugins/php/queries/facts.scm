; Extraction facts for PHP, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; require 'lib/x.php', and from this file's directory, require __DIR__ . '/x.php'. Each in
; parentheses too: require('lib/x.php').
; There `__DIR__` is the import's name too: a path that only spells it has none.
; `__DIR__ . 'x.php'`, a name beside the directory and not in it, is left out.
([
  (require_expression [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)])
  (require_expression (parenthesized_expression [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)]))
  (require_once_expression [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)])
  (require_once_expression (parenthesized_expression [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)]))
  (include_expression [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)])
  (include_expression (parenthesized_expression [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)]))
  (include_once_expression [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)])
  (include_once_expression (parenthesized_expression [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)]))
]) @import
(([
  (require_expression (binary_expression
    left: (name) @import.prefix @import.name (#eq? @import.prefix "__DIR__")
    operator: "."
    right: [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)]))
  (require_expression (parenthesized_expression (binary_expression
    left: (name) @import.prefix @import.name (#eq? @import.prefix "__DIR__")
    operator: "."
    right: [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)])))
  (require_once_expression (binary_expression
    left: (name) @import.prefix @import.name (#eq? @import.prefix "__DIR__")
    operator: "."
    right: [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)]))
  (require_once_expression (parenthesized_expression (binary_expression
    left: (name) @import.prefix @import.name (#eq? @import.prefix "__DIR__")
    operator: "."
    right: [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)])))
  (include_expression (binary_expression
    left: (name) @import.prefix @import.name (#eq? @import.prefix "__DIR__")
    operator: "."
    right: [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)]))
  (include_expression (parenthesized_expression (binary_expression
    left: (name) @import.prefix @import.name (#eq? @import.prefix "__DIR__")
    operator: "."
    right: [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)])))
  (include_once_expression (binary_expression
    left: (name) @import.prefix @import.name (#eq? @import.prefix "__DIR__")
    operator: "."
    right: [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)]))
  (include_once_expression (parenthesized_expression (binary_expression
    left: (name) @import.prefix @import.name (#eq? @import.prefix "__DIR__")
    operator: "."
    right: [(string (string_content) @import.source) (encapsed_string . (string_content) @import.source .)])))
]) @import
  (#match? @import.source "^/"))

; use Shop\Money\Amount; — a class the autoloader finds, not a file. Each
; clause is its own import (`use A, B;`); `use X\Route as R;` binds R; a bare
; `use Foo;` is a global class (composer's "" prefix may map it).
(namespace_use_declaration
  (namespace_use_clause
    !type . (qualified_name (name) @import.name .) @import.source .) @import)
(namespace_use_declaration
  (namespace_use_clause
    !type . [(name) (qualified_name)] @import.source
    alias: (name) @import.name) @import)
(namespace_use_declaration
  (namespace_use_clause !type . (name) @import.source @import.name .) @import)
; use Shop\{Item, Orders\Line, Cart as Basket};
(namespace_use_declaration
  !type
  (namespace_name) @import.prefix
  body: (namespace_use_group [
    (namespace_use_clause !type . (name) @import.source @import.name .) @import
    (namespace_use_clause
      !type . (qualified_name (name) @import.name .) @import.source .) @import
    (namespace_use_clause
      !type . [(name) (qualified_name)] @import.source
      alias: (name) @import.name) @import]))
; use function Shop\area, Shop\{first, second as other}; use const Shop\LIMIT; — found
; by the name a file declares, not by PSR-4, which autoloads classes only.
(namespace_use_declaration
  (namespace_use_clause
    type: ["function" "const"] . (qualified_name (name) @import.name .) @import.source .) @import)
(namespace_use_declaration
  (namespace_use_clause
    type: ["function" "const"] . (name) @import.source @import.name .) @import)
(namespace_use_declaration
  (namespace_use_clause
    type: ["function" "const"] . [(name) (qualified_name)] @import.source
    alias: (name) @import.name) @import)
(namespace_use_declaration
  type: ["function" "const"]
  (namespace_name) @import.prefix
  body: (namespace_use_group [
    (namespace_use_clause . (name) @import.source @import.name .) @import
    (namespace_use_clause
      . (qualified_name (name) @import.name .) @import.source .) @import
    (namespace_use_clause
      . [(name) (qualified_name)] @import.source
      alias: (name) @import.name) @import]))
; use Shop\{Item, function open as load}; — a group of classes with a function in it.
(namespace_use_declaration
  !type
  (namespace_name) @import.prefix
  body: (namespace_use_group [
    (namespace_use_clause type: ["function" "const"] . (name) @import.source @import.name .) @import
    (namespace_use_clause
      type: ["function" "const"] . (qualified_name (name) @import.name .) @import.source .) @import
    (namespace_use_clause
      type: ["function" "const"] . [(name) (qualified_name)] @import.source
      alias: (name) @import.name) @import]))

; `__construct(private Repo $repo)` declares the property too.
(property_promotion_parameter
  name: (variable_name (name) @name)) @definition.field.member

; PHPUnit naming: a test* method of a *Test class.
(class_declaration
  name: (name) @_c (#match? @_c "Test$")
  body: (declaration_list
    (method_declaration name: (name) @name (#match? @name "^test")) @test))
; #[Test] on a method of any name; a test* method is matched above.
(method_declaration
  attributes: (attribute_list
    (attribute_group
      (attribute [(name) @_a (qualified_name (name) @_a .)] (#eq? @_a "Test"))))
  name: (name) @name (#not-match? @name "^test")) @test
; Pest: it('adds', function () {...}), test('adds', fn () => ...), describe(...).
; Named by the text up to its first escape (`it('doesn\'t add', ...)` is `doesn`).
(function_call_expression
  function: (name) @_f (#any-of? @_f "it" "test")
  arguments: (arguments
    . (argument [
      (string . (escape_sequence)* . (string_content) @name)
      (encapsed_string . (string_content) @name .)])
    . (argument [(anonymous_function) (arrow_function)]))) @test
(function_call_expression
  function: (name) @_f (#eq? @_f "describe")
  arguments: (arguments
    . (argument [
      (string . (escape_sequence)* . (string_content) @name)
      (encapsed_string . (string_content) @name .)])
    . (argument [(anonymous_function) (arrow_function)]))) @test.suite

; Environment variables: getenv('X'), env('X') (Laravel), $_ENV['X'].
(function_call_expression
  function: (name) @_g (#any-of? @_g "getenv" "env")
  arguments: (arguments . (argument [(string) (encapsed_string . (string_content) .)] @literal.env_var)))
(subscript_expression
  (variable_name (name) @_v (#eq? @_v "_ENV"))
  [(string) (encapsed_string . (string_content) .)] @literal.env_var)

; SQL table names. Laravel: DB::table('users'), Schema::create('users', ...),
; a model's `protected $table = 'users';`. Doctrine: #[ORM\Table(name: 'users')].
(scoped_call_expression
  scope: (name) @_s (#any-of? @_s "DB" "Schema")
  name: (name) @_t (#any-of? @_t "table" "create")
  arguments: (arguments . (argument [(string) (encapsed_string . (string_content) .)] @literal.sql_table)))
(property_declaration
  (property_element
    name: (variable_name (name) @_p (#eq? @_p "table"))
    default_value: [(string) (encapsed_string . (string_content) .)] @literal.sql_table))
(attribute
  [(name) @_a (qualified_name (name) @_a .)] (#eq? @_a "Table")
  parameters: (arguments
    (argument
      name: (name) @_n (#eq? @_n "name")
      [(string) (encapsed_string . (string_content) .)] @literal.sql_table)))

; The class of `Conf::make()`, `Conf::$count`: `self`, `static` and `parent` are no names.
(scoped_call_expression scope: [(name) (qualified_name)] @name) @reference.type
(scoped_property_access_expression scope: [(name) (qualified_name)] @name) @reference.type
(binary_expression operator: "instanceof" right: [(name) (qualified_name)] @name) @reference.type
; `LIMIT`, `\Shop\LIMIT` where a value stands: a constant. A name in any other place is
; a declaration's, or a use the patterns above and tags.scm report as what it is; an
; argument's own name (`f(limit: 1)`) is the callee's.
((name) @name @reference.read
  (#not-has-parent? @name
    variable_name qualified_name relative_name namespace_name namespace_use_clause argument
    goto_statement named_label_statement property_hook use_as_clause use_instead_of_clause
    member_access_expression nullsafe_member_access_expression member_call_expression
    nullsafe_member_call_expression scoped_call_expression scoped_property_access_expression
    class_constant_access_expression attribute base_clause class_interface_clause
    use_declaration named_type object_creation_expression function_call_expression))
((qualified_name (name) @name) @reference.read
  (#not-has-parent? @reference.read
    variable_name qualified_name relative_name namespace_name namespace_use_clause argument
    goto_statement named_label_statement property_hook use_as_clause use_instead_of_clause
    member_access_expression nullsafe_member_access_expression member_call_expression
    nullsafe_member_call_expression scoped_call_expression scoped_property_access_expression
    class_constant_access_expression attribute base_clause class_interface_clause
    use_declaration named_type object_creation_expression function_call_expression))
(argument !name (name) @name) @reference.read
(argument name: (_) . (name) @name) @reference.read
; `$repo?->find()`.
(nullsafe_member_call_expression name: (name) @name) @reference.call
; `User::class`, `Status::Open`: the class, and the constant it holds.
(class_constant_access_expression . [(name) (qualified_name)] @name (_)) @reference.type
(class_constant_access_expression (_) . (name) @name (#not-eq? @name "class")) @reference.read
; `$x instanceof User`.
(binary_expression
  operator: "instanceof"
  right: [(name) (qualified_name)] @name) @reference.type

; `define('SHOP_DEBUG', false);` at the top of a file with no namespace declares
; a global constant. With a namespace in the string, or after a `namespace`
; statement, the constant is not the enclosing namespace's, which is where a
; definition would be put: none then. With named arguments
; (`define(value: 'red', constant_name: 'COLOR')`) the name is `constant_name`,
; wherever it stands. A function name is any case (`DEFINE(...)`).
((program
  (expression_statement
    (function_call_expression
      function: (name) @_d
      arguments: (arguments . (argument !name [
        (string (string_content) @name)
        (encapsed_string . (string_content) @name .)])))
    @definition.constant.until))
  (#match? @_d "^[dD][eE][fF][iI][nN][eE]$")
  (#not-match? @name "\\\\"))
((program
  (expression_statement
    (function_call_expression
      function: (name) @_d
      arguments: (arguments
        (argument name: (name) @_key [
          (string (string_content) @name)
          (encapsed_string . (string_content) @name .)])))
    @definition.constant.until))
  (#match? @_d "^[dD][eE][fF][iI][nN][eE]$")
  (#eq? @_key "constant_name")
  (#not-match? @name "\\\\"))
; What ends them is captured by itself: an optional statement in front of the
; `define` would leave a match unfinished at every `namespace` of the file.
(program (namespace_definition) @definition.until)
; After a `use function` that binds `define` (`use function Vendor\noop as define`,
; `use function Vendor\define`) it is another function. One that binds another
; name (`use function Vendor\helper`) leaves the builtin.
((program
  (namespace_use_declaration
    type: "function" [
      (namespace_use_clause alias: (name) @_fn)
      (namespace_use_clause !alias [(name) @_fn (qualified_name (name) @_fn .)])
      (namespace_use_group [
        (namespace_use_clause alias: (name) @_fn)
        (namespace_use_clause !alias [(name) @_fn (qualified_name (name) @_fn .)])])])
  @definition.until)
  (#match? @_fn "^[dD][eE][fF][iI][nN][eE]$"))
((program
  (namespace_use_declaration [
    (namespace_use_clause type: "function" alias: (name) @_fn)
    (namespace_use_clause !alias type: "function" [(name) @_fn (qualified_name (name) @_fn .)])
    (namespace_use_group [
      (namespace_use_clause type: "function" alias: (name) @_fn)
      (namespace_use_clause !alias type: "function" [
        (name) @_fn (qualified_name (name) @_fn .)])])])
  @definition.until)
  (#match? @_fn "^[dD][eE][fF][iI][nN][eE]$"))
; `use function Vendor\x, Vendor\noop as define`: the first clause says it for all.
((program
  (namespace_use_declaration
    . (namespace_use_clause type: "function") [
      (namespace_use_clause alias: (name) @_fn)
      (namespace_use_clause !alias [(name) @_fn (qualified_name (name) @_fn .)])])
  @definition.until)
  (#match? @_fn "^[dD][eE][fF][iI][nN][eE]$"))

; Routes. Laravel: Route::get('/users/{id}', [UserController::class, 'show']),
; with a closure, an invokable class or 'UserController@show', or a handler not
; named here (`$handler`; `C::HANDLER` too: only `::class` names a controller);
; after one or two other calls (Route::middleware('auth')->get(...)).
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
  arguments: (arguments
    . (comment)* . (argument [(string) (encapsed_string)] @route.path)
    . (comment)* . (argument [
      (string) @route.action
      (anonymous_function)
      (arrow_function)
      (_)
    ])) @definition.route
  (#set! route.text "Route"))
(member_call_expression
  object: [
    (scoped_call_expression scope: (name) @_r)
    (member_call_expression object: (scoped_call_expression scope: (name) @_r))
  ]
  (#eq? @_r "Route")
  name: (name) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options" "any")
  arguments: (arguments
    . (comment)* . (argument [(string) (encapsed_string)] @route.path)
    . (comment)* . (argument [
      (string) @route.action
      (anonymous_function)
      (arrow_function)
      (_)
    ])) @definition.route
  (#set! route.text "Route"))
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "match")
  arguments: (arguments
    . (comment)* . (argument (array_creation_expression (array_element_initializer (string) @route.method)))
    . (comment)* . (argument (string) @route.path)
    . (comment)* . (argument [
      (string) @route.action
      (anonymous_function)
      (arrow_function)
      (_)
    ])) @definition.route
  (#set! route.text "Route"))
(member_call_expression
  object: [
    (scoped_call_expression scope: (name) @_r)
    (member_call_expression object: (scoped_call_expression scope: (name) @_r))
  ]
  (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "match")
  arguments: (arguments
    . (comment)* . (argument (array_creation_expression (array_element_initializer (string) @route.method)))
    . (comment)* . (argument (string) @route.path)
    . (comment)* . (argument [
      (string) @route.action
      (anonymous_function)
      (arrow_function)
      (_)
    ])) @definition.route
  (#set! route.text "Route"))
; Only `C::class` names a controller, for a verb's or a resource's second
; argument and Route::match's third: `C::HANDLER` is a value, and its route is
; served by nothing named here.
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_v (#any-of? @_v "get" "post" "put" "patch" "delete" "head" "options" "any" "resource" "apiResource")
  arguments: (arguments
    . (comment)* . (argument)
    . (comment)* . (argument [
      (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_c .)
      (array_creation_expression
        . (array_element_initializer (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_c .))
        . (array_element_initializer (string) @route.action))
    ])) @route.part
  (#eq? @_c "class"))
(member_call_expression
  object: [
    (scoped_call_expression scope: (name) @_r)
    (member_call_expression object: (scoped_call_expression scope: (name) @_r))
  ]
  (#eq? @_r "Route")
  name: (name) @_v (#any-of? @_v "get" "post" "put" "patch" "delete" "head" "options" "any" "resource" "apiResource")
  arguments: (arguments
    . (comment)* . (argument)
    . (comment)* . (argument [
      (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_c .)
      (array_creation_expression
        . (array_element_initializer (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_c .))
        . (array_element_initializer (string) @route.action))
    ])) @route.part
  (#eq? @_c "class"))
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "match")
  arguments: (arguments
    . (comment)* . (argument)
    . (comment)* . (argument)
    . (comment)* . (argument [
      (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_c .)
      (array_creation_expression
        . (array_element_initializer (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_c .))
        . (array_element_initializer (string) @route.action))
    ])) @route.part
  (#eq? @_c "class"))
(member_call_expression
  object: [
    (scoped_call_expression scope: (name) @_r)
    (member_call_expression object: (scoped_call_expression scope: (name) @_r))
  ]
  (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "match")
  arguments: (arguments
    . (comment)* . (argument)
    . (comment)* . (argument)
    . (comment)* . (argument [
      (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_c .)
      (array_creation_expression
        . (array_element_initializer (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_c .))
        . (array_element_initializer (string) @route.action))
    ])) @route.part
  (#eq? @_c "class"))
; Route::view('/welcome', 'welcome') is a GET, Route::redirect('/old', '/new')
; takes every method: a view and a destination are no function.
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "view")
  arguments: (arguments
    . (comment)* . (argument [(string) (encapsed_string)] @route.path)
    . (comment)* . (argument)) @definition.route
  (#set! route.method "GET")
  (#set! route.text "Route"))
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_v (#any-of? @_v "redirect" "permanentRedirect")
  arguments: (arguments
    . (comment)* . (argument [(string) (encapsed_string)] @route.path)
    . (comment)* . (argument)) @definition.route
  (#set! route.text "Route"))
; Route::resource('photos', PhotoController::class)->only(['index']): seven routes,
; whatever names the controller (`Config::CONTROLLER`: served by none known).
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "resource")
  arguments: (arguments
    . (comment)* . (argument (string) @route.path)
    . (comment)* . (argument)) @definition.route
  (#set! route.resources "laravel")
  (#set! route.text "Route"))
(member_call_expression
  object: [
    (scoped_call_expression scope: (name) @_r)
    (member_call_expression object: (scoped_call_expression scope: (name) @_r))
  ]
  (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "resource")
  arguments: (arguments
    . (comment)* . (argument (string) @route.path)
    . (comment)* . (argument)) @definition.route
  (#set! route.resources "laravel")
  (#set! route.text "Route"))
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "apiResource")
  arguments: (arguments
    . (comment)* . (argument (string) @route.path)
    . (comment)* . (argument)) @definition.route
  (#set! route.resources "laravel.api")
  (#set! route.text "Route"))
(member_call_expression
  object: [
    (scoped_call_expression scope: (name) @_r)
    (member_call_expression object: (scoped_call_expression scope: (name) @_r))
  ]
  (#eq? @_r "Route")
  name: (name) @_v (#eq? @_v "apiResource")
  arguments: (arguments
    . (comment)* . (argument (string) @route.path)
    . (comment)* . (argument)) @definition.route
  (#set! route.resources "laravel.api")
  (#set! route.text "Route"))
(member_call_expression
  object: (_
    name: (name) @_v (#any-of? @_v "resource" "apiResource")
    arguments: (arguments) @route.part)
  name: (name) @_o (#eq? @_o "only")
  arguments: (arguments) @route.only)
(member_call_expression
  object: (_
    name: (name) @_v (#any-of? @_v "resource" "apiResource")
    arguments: (arguments) @route.part)
  name: (name) @_o (#eq? @_o "except")
  arguments: (arguments) @route.except)
; Route::prefix('admin')->group(...), Route::group(['prefix' => 'admin'], ...),
; Route::controller(UserController::class)->group(...).
(member_call_expression
  object: (scoped_call_expression
    scope: (name) @_r (#eq? @_r "Route")
    name: (name) @_p (#eq? @_p "prefix")
    arguments: (arguments . (comment)* . (argument [(string) (encapsed_string)] @route.path)))
  name: (name) @_g (#eq? @_g "group")
  arguments: (arguments (argument (anonymous_function) @route.prefix)))
(member_call_expression
  object: (member_call_expression
    object: (scoped_call_expression scope: (name) @_r (#eq? @_r "Route"))
    name: (name) @_p (#eq? @_p "prefix")
    arguments: (arguments . (comment)* . (argument [(string) (encapsed_string)] @route.path)))
  name: (name) @_g (#eq? @_g "group")
  arguments: (arguments (argument (anonymous_function) @route.prefix)))
(member_call_expression
  object: (member_call_expression object: (scoped_call_expression
    scope: (name) @_r (#eq? @_r "Route")
    name: (name) @_p (#eq? @_p "prefix")
    arguments: (arguments . (comment)* . (argument [(string) (encapsed_string)] @route.path))))
  name: (name) @_g (#eq? @_g "group")
  arguments: (arguments (argument (anonymous_function) @route.prefix)))
(member_call_expression
  object: (scoped_call_expression
    scope: (name) @_r (#eq? @_r "Route")
    name: (name) @_p (#eq? @_p "controller")
    arguments: (arguments . (comment)* . (argument (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_class .) (#eq? @_class "class"))))
  name: (name) @_g (#eq? @_g "group")
  arguments: (arguments (argument (anonymous_function) @route.prefix)))
(member_call_expression
  object: (member_call_expression
    object: (scoped_call_expression scope: (name) @_r (#eq? @_r "Route"))
    name: (name) @_p (#eq? @_p "controller")
    arguments: (arguments . (comment)* . (argument (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_class .) (#eq? @_class "class"))))
  name: (name) @_g (#eq? @_g "group")
  arguments: (arguments (argument (anonymous_function) @route.prefix)))
(member_call_expression
  object: (member_call_expression object: (scoped_call_expression
    scope: (name) @_r (#eq? @_r "Route")
    name: (name) @_p (#eq? @_p "controller")
    arguments: (arguments . (comment)* . (argument (class_constant_access_expression . [(name) (qualified_name)] @route.controller . (name) @_class .) (#eq? @_class "class")))))
  name: (name) @_g (#eq? @_g "group")
  arguments: (arguments (argument (anonymous_function) @route.prefix)))
(scoped_call_expression
  scope: (name) @_r (#eq? @_r "Route")
  name: (name) @_g (#eq? @_g "group")
  arguments: (arguments
    . (comment)* . (argument
      (array_creation_expression
        (array_element_initializer
          . (string) @_k (#match? @_k "^.prefix.$")
          . (string) @route.path)))
    . (comment)* . (argument (anonymous_function) @route.prefix)))
; Route::prefix('admin')->get('/users', ...), other calls between them or not.
(member_call_expression
  object: [
    (scoped_call_expression
    scope: (name) @_r (#eq? @_r "Route")
    name: (name) @_p (#eq? @_p "prefix")
    arguments: (arguments . (comment)* . (argument [(string) (encapsed_string)] @route.path)))
    (member_call_expression object: (scoped_call_expression
    scope: (name) @_r (#eq? @_r "Route")
    name: (name) @_p (#eq? @_p "prefix")
    arguments: (arguments . (comment)* . (argument [(string) (encapsed_string)] @route.path))))
  ]
  name: (name) @_v (#any-of? @_v "get" "post" "put" "patch" "delete" "head" "options" "any")
  arguments: (arguments) @route.prefix)
; Symfony: #[Route('/users/{id}', methods: ['GET'])] on an action, after its class's;
; a named argument double-quoted when nothing is interpolated in it.
(method_declaration
  attributes: (attribute_list
    (attribute_group
      (attribute [(name) @_a (qualified_name (name) @_a .)] (#eq? @_a "Route")) @definition.route))
  (#set! route.text "Route")) @route.handler
(attribute
  [(name) @_a (qualified_name (name) @_a .)] (#eq? @_a "Route")
  parameters: (arguments
    . (comment)* . (argument !name [(string) (encapsed_string)] @route.path))) @route.part
(attribute
  [(name) @_a (qualified_name (name) @_a .)] (#eq? @_a "Route")
  parameters: (arguments
    (argument name: (name) @_k (#eq? @_k "path") [(string) (encapsed_string . (string_content) .)] @route.path))) @route.part
(attribute
  [(name) @_a (qualified_name (name) @_a .)] (#eq? @_a "Route")
  parameters: (arguments
    (argument
      name: (name) @_k (#eq? @_k "methods")
      [
        (string) @route.method
        (encapsed_string . (string_content) .) @route.method
        (array_creation_expression
          (array_element_initializer [(string) (encapsed_string . (string_content) .)] @route.method))
      ]))) @route.part
(class_declaration
  attributes: (attribute_list
    (attribute_group
      (attribute
        [(name) @_a (qualified_name (name) @_a .)] (#eq? @_a "Route")
        parameters: (arguments
          . (comment)* . (argument !name [(string) (encapsed_string)] @route.path)))))) @route.prefix
(class_declaration
  attributes: (attribute_list
    (attribute_group
      (attribute
        [(name) @_a (qualified_name (name) @_a .)] (#eq? @_a "Route")
        parameters: (arguments
          (argument name: (name) @_k (#eq? @_k "path") [(string) (encapsed_string . (string_content) .)] @route.path)))))) @route.prefix

; Property reads: `$order->total`, `$order?->total`, `self::$count`, and
; writes: `$order->total = 1`, `self::$count += 1`, `$o->n++`. An array is a
; value: `$this->lines[] = $x` and `self::$seen[$k] = 1` write the property.
; A call of the name is the more specific reference.
(member_access_expression name: (name) @name) @reference.read
(nullsafe_member_access_expression name: (name) @name) @reference.read
(scoped_property_access_expression
  scope: (_) @qualifier
  name: (variable_name (name) @name)) @reference.read
([
  (assignment_expression left: (member_access_expression name: (name) @name))
  (assignment_expression
    left: (subscript_expression . (member_access_expression name: (name) @name)))
  (assignment_expression
    left: (subscript_expression
      . (subscript_expression . (member_access_expression name: (name) @name))))
  (augmented_assignment_expression left: (member_access_expression name: (name) @name))
  (augmented_assignment_expression
    left: (subscript_expression . (member_access_expression name: (name) @name)))
  (update_expression argument: (member_access_expression name: (name) @name))
]) @reference.write
([
  (assignment_expression
    left: (scoped_property_access_expression
      scope: (_) @qualifier
      name: (variable_name (name) @name)))
  (assignment_expression
    left: (subscript_expression
      . (scoped_property_access_expression
        scope: (_) @qualifier
        name: (variable_name (name) @name))))
  (assignment_expression
    left: (subscript_expression
      . (subscript_expression
        . (scoped_property_access_expression
          scope: (_) @qualifier
          name: (variable_name (name) @name)))))
  (augmented_assignment_expression
    left: (scoped_property_access_expression
      scope: (_) @qualifier
      name: (variable_name (name) @name)))
  (augmented_assignment_expression
    left: (subscript_expression
      . (scoped_property_access_expression
        scope: (_) @qualifier
        name: (variable_name (name) @name))))
  (update_expression
    argument: (scoped_property_access_expression
      scope: (_) @qualifier
      name: (variable_name (name) @name)))
]) @reference.write

; What PHP runs by its name: `$till->gone`, `(string) $till`, the end of a till.
((method_declaration name: (name) @definition.implicit)
  (#any-of? @definition.implicit
    "__destruct" "__call" "__callStatic" "__get" "__set" "__isset" "__unset" "__sleep" "__wakeup"
    "__serialize" "__unserialize" "__toString" "__invoke" "__set_state" "__clone" "__debugInfo"))
