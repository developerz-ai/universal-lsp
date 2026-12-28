; Extraction facts for Ruby, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(call
  method: (identifier) @_m (#any-of? @_m "require" "require_relative" "load")
  arguments: (argument_list . (string (string_content) @import.source))) @import
; `super`, `super(1)`: the next method of the name of the one it is in (extraction).
(super) @name @reference.call
(class superclass: (superclass (constant) @name)) @reference.inherit
(class superclass: (superclass (scope_resolution name: (constant) @name))) @reference.inherit
; `class Async < self` in the body of Report: extraction names that one.
(class superclass: (superclass (self) @name)) @reference.inherit
; `include Comparable` as a statement of a class or module body: the includer
; has it. Anywhere else in the body (`include M if x`, an arm, a loop, a block,
; a rescue) it may not run: guarded, below. In a method, or outside any class,
; no class has it (extraction weighs where it sits).
[
  (class body: (body_statement
    (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit))
  (module body: (body_statement
    (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit))
]
(assignment
  left: (constant)
  right: (call
    receiver: (constant) @_base (#any-of? @_base "Class" "Module" "Struct" "Data")
    block: (_ body: (_ (call
      !receiver
      method: (identifier) @_m (#any-of? @_m "include" "prepend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit))))
; `extend M`, `self.extend M` (`self` with parentheses or comments about it), and
; any of the three in `class << self`: the class itself has M's methods, its
; instances do not, and M's constants are no ancestor's its methods see. What has
; M is the singleton class of the class around, which no definition is. As a
; statement of a class or module body; anywhere else (`extend M if x`, an arm, a
; block) it may not run: guarded, below. `Other.extend M` is not that class's: an
; unnamed base, further below.
[
  (class body: (body_statement
    (call
      !receiver
      method: (identifier) @_m (#eq? @_m "extend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.singleton))
  (module body: (body_statement
    (call
      !receiver
      method: (identifier) @_m (#eq? @_m "extend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.singleton))
  (class body: (body_statement
    (call
      receiver: (_) @_on (#match? @_on "^([(\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*self([)\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*$")
      method: (identifier) @_m (#eq? @_m "extend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.singleton))
  (module body: (body_statement
    (call
      receiver: (_) @_on (#match? @_on "^([(\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*self([)\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*$")
      method: (identifier) @_m (#eq? @_m "extend")
      arguments: (argument_list
        [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.singleton))
]
(call
  !receiver
  method: (identifier) @_m (#eq? @_m "extend")
  arguments: (argument_list
    [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.singleton.guarded
(call
  receiver: (_) @_on (#match? @_on "^([(\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*self([)\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*$")
  method: (identifier) @_m (#eq? @_m "extend")
  arguments: (argument_list
    [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.singleton.guarded
(singleton_class body: (body_statement
  (call
    !receiver
    method: (identifier) @_m (#any-of? @_m "include" "prepend")
    arguments: (argument_list
      [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.singleton))
; One under a condition there is no class's either.
(singleton_class body: (_) @scope.other_self)
; A block whose `self` is not the class around it: a class with no name made
; by Class.new, Module.new, Struct.new or Data.define (`::Class.new` too) and
; no other call (`Class.tap { ... }` runs in the class around it), or one run
; on another object (`x.instance_eval { ... }` and its kin; `self.class_eval`,
; `(self).class_eval` too, with any `#` or `=begin` comments, runs in the
; class around it, like a bare
; `class_eval`). An `include`
; anywhere in it is no enclosing class's (extraction). `X = Struct.new do`
; above names its class.
(call
  receiver: [(constant) @_base (scope_resolution !scope name: (constant) @_base)]
  (#any-of? @_base "Class" "Module" "Struct")
  method: (identifier) @_new (#eq? @_new "new")
  block: (_) @scope.other_self)
(call
  receiver: [(constant) @_base (scope_resolution !scope name: (constant) @_base)]
  (#eq? @_base "Data")
  method: (identifier) @_define (#eq? @_define "define")
  block: (_) @scope.other_self)
(call
  receiver: (_) @_on (#not-match? @_on "^([(\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*self([)\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*$")
  method: (identifier) @_eval (#any-of? @_eval "instance_eval" "instance_exec" "class_eval"
    "class_exec" "module_eval" "module_exec")
  block: (_) @scope.other_self)
; Called on something (`base.extend(M)`): what has it is not named. `self.extend
; M` is the class's own, above; `self.include M` is not told from any other.
(call
  receiver: (_)
  method: (identifier) @_m (#any-of? @_m "include" "prepend")
  arguments: (argument_list
    [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.unnamed
(call
  receiver: (_) @_on (#not-match? @_on "^([(\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*self([)\\s]|#[^\\n]*(\\n|$)|=begin([ \\t][^\\n]*)?(\\n(?!=end(\\s|$))[^\\n]*)*\\n=end([ \\t][^\\n]*)?(\\n|$))*$")
  method: (identifier) @_m (#eq? @_m "extend")
  arguments: (argument_list
    [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.unnamed
(call
  receiver: [(constant) (scope_resolution)]
  method: (identifier) @_send (#any-of? @_send "send" "public_send" "__send__")
  arguments: (argument_list . (simple_symbol) @_m (#any-of? @_m ":include" ":prepend" ":extend")
    [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.unnamed
; Any other: guarded where a class body runs it; in a method, a script or a
; spec's block, no class has it (extraction weighs where it sits).
(call
  !receiver
  method: (identifier) @_m (#any-of? @_m "include" "prepend")
  arguments: (argument_list
    [(constant) @name (scope_resolution name: (constant) @name)])) @reference.inherit.guarded
(call
  receiver: [(constant) @name (scope_resolution name: (constant) @name)]
  method: (identifier) @_new (#eq? @_new "new")) @reference.instantiate
(assignment left: (identifier) @name) @reference.write
; `x.level = v` calls `level=` (plugin.lua `setter_suffix`).
(assignment left: (call method: (identifier) @name)) @reference.write
(left_assignment_list (call method: (identifier) @name)) @reference.write
; `x.level += 1` calls `level`, then `level=`.
(operator_assignment left: (call method: (identifier) @name)) @reference.write.also

; Instance and class variables belong to the class, whichever method sets them.
(assignment left: [(instance_variable) (class_variable)] @name) @definition.field.member
(assignment left: (left_assignment_list
  [(instance_variable) (class_variable)] @name @definition.field.member))
(operator_assignment
  left: [(instance_variable) (class_variable)] @name) @definition.field.member
(assignment left: [(instance_variable) (class_variable)] @name) @reference.write
[(instance_variable) (class_variable)] @name @reference.read

; Constants; `Info = Struct.new(...) do` defines a class.
((assignment left: (constant) @name right: (_) @_value) @definition.constant
  (#not-match? @_value "^(::)?(Struct|Class|Data|Module)\\.(new|define)\\b"))
(assignment
  left: (constant) @name
  right: (call
    receiver: [(constant) (scope_resolution name: (constant))] @_base
      (#any-of? @_base "Struct" "Class" "Data" "::Struct" "::Class" "::Data")
    method: (identifier) @_new (#any-of? @_new "new" "define"))) @definition.class
(assignment
  left: (constant) @name
  right: (call
    receiver: (constant) @_base (#eq? @_base "Module")
    method: (identifier) @_new (#eq? @_new "new"))) @definition.module

; `define_method(:area) { ... }` defines the method `area`.
((call
  !receiver
  method: (identifier) @_m (#eq? @_m "define_method")
  arguments: (argument_list . [
    (simple_symbol) @name
    (string . (string_content) @name .)
  ])) @definition.method
  (#strip! @name "^:"))

; `alias_method :length, :size` defines the method `length`.
((call
  !receiver
  method: (identifier) @_m (#eq? @_m "alias_method")
  arguments: (argument_list . (simple_symbol) @name)) @definition.method
  (#strip! @name "^:"))

; `class Admin::UsersController`, `class A::B::C::D`: the path before the name
; is its owner.
((class
  name: (scope_resolution scope: (_) @qualifier name: (constant) @name)) @definition.class
  (#not-match? @qualifier "^::"))
((module
  name: (scope_resolution scope: (_) @qualifier name: (constant) @name)) @definition.module
  (#not-match? @qualifier "^::"))
; `class ::Rooted::Thing`, `class ::A::B::C::Thing`: owned by the path from the
; root, at any depth, whatever module the line is written in; `class ::Thing`,
; by the root alone.
((class
  name: (scope_resolution scope: (_) @qualifier.absolute name: (constant) @name)) @definition.class
  (#match? @qualifier.absolute "^::")
  (#strip! @qualifier.absolute "^::"))
((module
  name: (scope_resolution scope: (_) @qualifier.absolute name: (constant) @name)) @definition.module
  (#match? @qualifier.absolute "^::")
  (#strip! @qualifier.absolute "^::"))
(class
  name: (scope_resolution !scope "::" @qualifier name: (constant) @name)) @definition.class
(module
  name: (scope_resolution !scope "::" @qualifier name: (constant) @name)) @definition.module

; `$verbose = false` at the top of a file declares the global.
(program (assignment left: (global_variable) @name) @definition.variable)

; `attr_accessor :realm` defines the method `realm`.
((call
  !receiver
  method: (identifier) @_attr (#any-of? @_attr "attr_reader" "attr_accessor")
  arguments: (argument_list (simple_symbol) @name @definition.method))
  (#strip! @name "^:"))
((call
  !receiver
  method: (identifier) @_attr (#any-of? @_attr "attr_writer" "attr_accessor")
  arguments: (argument_list (simple_symbol) @name @definition.method.setter))
  (#strip! @name "^:"))

; `delegate :total, to: :cart` defines `total`, which calls the cart's; `prefix: true` makes it
; `cart_total` (analysis/src/extract/ruby_delegates.cpp). So do Forwardable's `def_delegators
; :@cart, :total`, `def_delegator :@cart, :total, :sum` and `delegate [:total] => :@cart`.
((call
  !receiver
  method: (identifier) @_m (#any-of? @_m "delegate" "instance_delegate")
  arguments: (argument_list [
    (simple_symbol) @name @definition.method.delegated
    (pair key: [
      (simple_symbol) @name @definition.method.delegated
      (array (simple_symbol) @name @definition.method.delegated)
    ])
  ]))
  (#strip! @name "^:"))
((call
  !receiver
  method: (identifier) @_m (#any-of? @_m "def_delegators" "def_instance_delegators")
  arguments: (argument_list . (_) (simple_symbol) @name @definition.method.delegated))
  (#strip! @name "^:"))
((call
  !receiver
  method: (identifier) @_m (#any-of? @_m "def_delegator" "def_instance_delegator")
  arguments: (argument_list . (_) . (simple_symbol) @name @definition.method.delegated .))
  (#strip! @name "^:"))
((call
  !receiver
  method: (identifier) @_m (#any-of? @_m "def_delegator" "def_instance_delegator")
  arguments: (argument_list
    . (_) . (simple_symbol) . (simple_symbol) @name)) @definition.method.delegated
  (#strip! @name "^:"))

; RSpec, minitest/test-unit, shoulda (`should "close" do`).
(call
  method: (identifier) @_m (#any-of? @_m "describe" "context")
  arguments: (argument_list . [(string) (constant) (scope_resolution)] @name)) @test.suite
(call
  method: (identifier) @_m (#any-of? @_m "it" "specify" "test" "should")
  arguments: (argument_list . (string) @name)) @test
; An example without a title: `it { is_expected.to be_open }`.
(call
  !receiver
  method: (identifier) @name (#any-of? @name "it" "specify")
  !arguments
  block: (_)) @test
((method name: (identifier) @name) @test (#match? @name "^test_"))
; And a method of a program that is only called so (`def test_file?(name)`), or one of a module of
; tests that others include: in a module, on a class, in a class that neither its name nor its
; superclass's calls one of tests, and one that has to be given something.
(module body: (body_statement
  (method name: (identifier) @name) @test.named (#match? @name "^test_")))
(singleton_class body: (body_statement
  (method name: (identifier) @name) @test.named (#match? @name "^test_")))
(class
  name: (_) @_c (#not-match? @_c "Test|Spec|Case")
  !superclass
  body: (body_statement
    (method name: (identifier) @name) @test.named (#match? @name "^test_")))
(class
  name: (_) @_c (#not-match? @_c "Test|Spec|Case")
  superclass: (superclass (_) @_s (#not-match? @_s "Test|Spec|Case"))
  body: (body_statement
    (method name: (identifier) @name) @test.named (#match? @name "^test_")))
(method
  name: (identifier) @name (#match? @name "^test_")
  parameters: (method_parameters . (identifier))) @test.named

; Environment variables: ENV["X"], ENV.fetch("X").
(element_reference
  object: (constant) @_env (#eq? @_env "ENV")
  .
  (string) @literal.env_var)
(call
  receiver: (constant) @_env (#eq? @_env "ENV")
  method: (identifier) @_m (#any-of? @_m "fetch" "key?")
  arguments: (argument_list . (string) @literal.env_var))

; Rails: `belongs_to :bar` is of a Bar, `has_many :bars` too (plugin.lua `associations`), and
; `class_name: "Foo::Bar"` says which class whole. One `through:` another is of what that is
; of, a `polymorphic:` one of any class: neither says it by its name, nor does one in a
; `with_options` that has the class.
(call
  !receiver
  method: (identifier) @_m (#any-of? @_m "belongs_to" "has_one")
  arguments: (argument_list . (simple_symbol) @name)) @reference.association
(call
  !receiver
  method: (identifier) @_m (#any-of? @_m "has_many" "has_and_belongs_to_many")
  arguments: (argument_list . (simple_symbol) @name)) @reference.association.many
(call
  !receiver
  method: (identifier) @_m
    (#any-of? @_m "belongs_to" "has_one" "has_many" "has_and_belongs_to_many")
  arguments: (argument_list
    (pair
      key: [(hash_key_symbol) (simple_symbol)] @_k (#any-of? @_k "class_name" ":class_name")
      value: (string . (string_content) @name .
        (#match? @name "^(::)?[A-Z][A-Za-z0-9_]*(::[A-Z][A-Za-z0-9_]*)*$"))))) @reference.association
(call
  !receiver
  method: (identifier) @_m
    (#any-of? @_m "belongs_to" "has_one" "has_many" "has_and_belongs_to_many")
  arguments: (argument_list
    . (simple_symbol) @reference.skip
    (pair
      key: [(hash_key_symbol) (simple_symbol)] @_k
        (#any-of? @_k "class_name" ":class_name" "through" ":through" "polymorphic" ":polymorphic"))))
(call
  method: (identifier) @_w (#eq? @_w "with_options")
  arguments: (argument_list
    (pair
      key: [(hash_key_symbol) (simple_symbol)] @_k
        (#any-of? @_k "class_name" ":class_name" "through" ":through" "polymorphic" ":polymorphic")))
  block: (_ body: (_
    (call
      method: (identifier) @_m
        (#any-of? @_m "belongs_to" "has_one" "has_many" "has_and_belongs_to_many")
      arguments: (argument_list . (simple_symbol) @reference.skip)))))

; Zeitwerk's roots beside `app/*` (plugin.lua `autoload`): `config.autoload_lib(ignore: %w[tasks])`,
; `config.autoload_paths << root.join("lib")`, `+= %W[#{config.root}/lib]`, `.push("lib")`.
((call method: (identifier) @literal.autoload_root)
  (#any-of? @literal.autoload_root "autoload_lib" "autoload_lib_once")
  (#strip! @literal.autoload_root "^autoload_|_once$"))
(call
  method: (identifier) @_m (#any-of? @_m "autoload_lib" "autoload_lib_once")
  arguments: (argument_list
    (pair
      key: (hash_key_symbol) @_k (#eq? @_k "ignore")
      value: [
        (string (string_content) @literal.autoload_ignore)
        (string_array (bare_string) @literal.autoload_ignore)
        (array (string (string_content) @literal.autoload_ignore))
      ])))
(binary
  left: (call method: (identifier) @_m)
    (#any-of? @_m "autoload_paths" "eager_load_paths" "autoload_once_paths")
  operator: "<<"
  right: [
    (string) @literal.autoload_root
    (call method: (identifier) @_j (#eq? @_j "join") arguments: (_) @literal.autoload_root)
    (call receiver: (call
      method: (identifier) @_j (#eq? @_j "join") arguments: (_) @literal.autoload_root))
  ])
(operator_assignment
  left: (call method: (identifier) @_m)
    (#any-of? @_m "autoload_paths" "eager_load_paths" "autoload_once_paths")
  right: [
    (string_array (bare_string) @literal.autoload_root)
    (array [
      (string) @literal.autoload_root
      (call method: (identifier) @_j (#eq? @_j "join") arguments: (_) @literal.autoload_root)
      (call receiver: (call
        method: (identifier) @_j (#eq? @_j "join") arguments: (_) @literal.autoload_root))
    ])
  ])
(call
  receiver: (call method: (identifier) @_m)
    (#any-of? @_m "autoload_paths" "eager_load_paths" "autoload_once_paths")
  method: (identifier) @_add (#any-of? @_add "push" "unshift" "append" "prepend")
  arguments: (argument_list [
    (string) @literal.autoload_root
    (call method: (identifier) @_j (#eq? @_j "join") arguments: (_) @literal.autoload_root)
    (call receiver: (call
      method: (identifier) @_j (#eq? @_j "join") arguments: (_) @literal.autoload_root))
  ]))
; Words that keep their capitals: `has_one :http_request` is of an HTTPRequest.
(call
  method: (identifier) @_m (#eq? @_m "acronym")
  arguments: (argument_list . (string (string_content) @literal.acronym)))
; The gems the project asks for. `twilio-ruby` and `ruby-openai` are named after what they
; define, as every gem is by convention: `aws-sdk-s3` defines an `Aws`.
(call
  !receiver
  method: (identifier) @_m (#eq? @_m "gem")
  arguments: (argument_list . (string (string_content) @literal.library))
  (#strip! @literal.library "^ruby-"))
(call
  method: (identifier) @_m
    (#any-of? @_m "add_dependency" "add_runtime_dependency" "add_development_dependency")
  arguments: (argument_list . (string (string_content) @literal.library))
  (#strip! @literal.library "^ruby-"))

; SQL table names: self.table_name = "users".
(assignment
  left: (call
    receiver: (self)
    method: (identifier) @_t (#eq? @_t "table_name"))
  right: (string) @literal.sql_table)

; Routes. Rails: what `routes.draw do ... end` says, read by Rails' own rules
; (analysis/src/extract/rails_routes.cpp); a `draw` on anything else
; (`canvas.draw do`) is no router's. Sinatra, Grape: get "/users/:id" do.
(call
  receiver: [(call method: (identifier) @_r) (identifier) @_r] (#eq? @_r "routes")
  method: (identifier) @_d (#eq? @_d "draw")
  block: (_) @route.rails
  (#set! route.text "draw do {"))
(call
  !receiver
  method: (identifier) @route.method (#any-of? @route.method "get" "post" "put" "patch" "delete" "head" "options")
  arguments: (argument_list
    . (comment)* . (string . (string_content) @route.path (#match? @route.path "^/")))
  block: (_) @definition.route
  (#set! route.text "get|post|put|patch|delete|head|options '/ \"/ ('/ (\"/"))
(call
  !receiver
  method: (identifier) @_n (#eq? @_n "namespace")
  arguments: (argument_list . (comment)* . (string . (string_content) @route.path (#match? @route.path "^/")))
  block: (_) @route.prefix)

; Methods that a call defines.
; `Point = Struct.new(:x, :y)`, `class Point < Data.define(:x, :y)`: a reader of each member. A
; Struct's writers are none here: nobody wrote one, and nobody can take it out.
((assignment
  left: (constant)
  right: (call
    receiver: [(constant) (scope_resolution !scope name: (constant))] @_base
      (#any-of? @_base "Struct" "::Struct" "Data" "::Data")
    method: (identifier) @_new (#any-of? @_new "new" "define")
    arguments: (argument_list (simple_symbol) @name @definition.method)))
  (#strip! @name "^:"))
((class superclass: (superclass (call
  receiver: [(constant) (scope_resolution !scope name: (constant))] @_base
    (#any-of? @_base "Struct" "::Struct" "Data" "::Data")
  method: (identifier) @_new (#any-of? @_new "new" "define")
  arguments: (argument_list (simple_symbol) @name @definition.method))))
  (#strip! @name "^:"))

; Rails: `scope :open, -> { where(closed_at: nil) }` is a method of the model itself. In routes
; a `scope :admin, module: "admin"` has options there, or nothing.
((call
  !receiver
  method: (identifier) @_m (#eq? @_m "scope")
  arguments: (argument_list
    . (simple_symbol) @name
    . [(lambda) (call) (constant) (scope_resolution)])) @definition.method.static
  (#strip! @name "^:"))

; RSpec: `let(:till) { ... }` and `subject(:till) { ... }` are methods of their example group
; (analysis/extract/block_scopes.hpp), and either `subject` is one called so.
((call
  !receiver
  method: (identifier) @_m
    (#any-of? @_m "let" "let!" "let_it_be" "let_it_be!" "subject" "subject!")
  arguments: (argument_list . [(simple_symbol) @name (string . (string_content) @name .)])
  block: (_)) @definition.method
  (#strip! @name "^:"))
(call
  !receiver
  method: (identifier) @name (#eq? @name "subject")
  block: (_)) @definition.method

; Titled parts, which no name in code leads to: shared examples, tasks of Rake (`task :sweep,
; [:days] => :environment do`).
((call
  method: (identifier) @_m
    (#any-of? @_m "shared_examples" "shared_examples_for" "shared_context")
  arguments: (argument_list . [(simple_symbol) @name (string . (string_content) @name .)])
  block: (_)) @definition.section.title
  (#strip! @name "^:"))
((call
  !receiver
  method: (identifier) @_m (#any-of? @_m "task" "multitask")
  arguments: (argument_list . [
    (simple_symbol) @name
    (string . (string_content) @name .)
    (pair key: [
      (hash_key_symbol) @name
      (simple_symbol) @name
      (string . (string_content) @name .)
    ])
  ])
  block: (_)) @definition.section.title
  (#strip! @name "^:"))

; FactoryBot and Fabrication: `factory :till` is a titled part too, and makes a Till, or what `class:`
; says (extract/ruby_factories.hpp). Who asks for one by its name has an edge to it, and
; `create(:till)` has the type of what it makes. Each pattern here starts at every call of a Ruby
; file, so what can share one does.
((call
  !receiver
  method: (_) @_m (#any-of? @_m "factory" "Fabricator")
  arguments: (argument_list . [
    (simple_symbol) @name @provider.name
    (string . (string_content) @name @provider.name .)
  ])) @definition.section.title @provider @reference.association
  (#strip! @name "^:"))
(call
  !receiver
  method: (_) @_m (#any-of? @_m "factory" "Fabricator")
  arguments: (argument_list
    (pair
      key: (_) @_k (#any-of? @_k "aliases" ":aliases")
      value: [
        (array (simple_symbol) @provider.name)
        (symbol_array (bare_symbol) @provider.name)
        (simple_symbol) @provider.name
      ]))) @provider
(call
  !receiver
  method: (_) @_m (#any-of? @_m "factory" "Fabricator")
  arguments: (argument_list
    (pair
      key: (_) @_k (#any-of? @_k "class" ":class" "class_name" ":class_name" "from" ":from")
      value: (string . (string_content) @name .
        (#match? @name "^(::)?[A-Z][A-Za-z0-9_]*(::[A-Z][A-Za-z0-9_]*)*$"))))) @reference.association
; `factory :kid, parent: :till`, `association :drawer, factory: [:till, :open]`.
((call
  !receiver
  method: (_) @_m (#any-of? @_m "factory" "Fabricator" "association")
  arguments: (argument_list
    (pair
      key: (_) @_k
        (#any-of? @_k "parent" ":parent" "from" ":from" "factory" ":factory")
      value: [
        (simple_symbol) @name
        (array . (simple_symbol) @name)
        (symbol_array . (bare_symbol) @name)
      ]))) @reference.call
  (#set! reference.receiver "?provided[]")
  (#strip! @name "^:"))
(call
  !receiver
  method: (identifier) @_m (#eq? @_m "association")
  arguments: (argument_list
    . (simple_symbol) @reference.skip
    (pair key: (_) @_k (#any-of? @_k "factory" ":factory"))))
; A name alone in the body of one is what the factory of that name makes, where there is one.
(call
  !receiver
  method: (_) @_m (#any-of? @_m "factory" "trait" "Fabricator")
  block: (_ body: (_ (identifier) @name @reference.provided)))
((call
  !receiver
  method: (_) @_m (#any-of? @_m "create" "build" "build_stubbed" "Fabricate")
  arguments: (argument_list . (simple_symbol) @name)) @reference.provided
  (#strip! @name "^:"))
((call
  receiver: (constant) @_on (#any-of? @_on "FactoryBot" "FactoryGirl" "Fabricate")
  method: (identifier) @_m (#any-of? @_m "create" "build" "build_stubbed")
  arguments: (argument_list . (simple_symbol) @name @reference.provided))
  (#strip! @name "^:"))
; A list of them, a hash, or what is made with another: it names the factory, and is no Till.
((call
  !receiver
  method: (identifier) @_m
    (#any-of? @_m "create_list" "build_list" "build_stubbed_list" "create_pair" "build_pair"
      "attributes_for" "association")
  arguments: (argument_list . (simple_symbol) @name)) @reference.call
  (#set! reference.receiver "?provided[]")
  (#strip! @name "^:"))
((call
  receiver: (constant) @_on (#any-of? @_on "FactoryBot" "FactoryGirl" "Fabricate")
  method: (identifier) @_m
    (#any-of? @_m "create_list" "build_list" "build_stubbed_list" "create_pair" "build_pair"
      "attributes_for")
  arguments: (argument_list . (simple_symbol) @name @reference.call))
  (#set! reference.receiver "?provided[]")
  (#strip! @name "^:"))

; `till[0]`, `a <=> b`; and what Ruby itself runs by its name.
(method name: (operator) @definition.implicit)
(singleton_method name: (operator) @definition.implicit)
([(method name: (identifier) @definition.implicit)
  (singleton_method name: (identifier) @definition.implicit)]
  (#any-of? @definition.implicit
    "method_missing" "respond_to_missing?" "const_missing" "method_added" "singleton_method_added"
    "inherited" "included" "extended" "prepended" "initialize_copy" "initialize_dup"
    "initialize_clone" "coerce" "to_s" "to_str" "to_a" "to_ary" "to_proc" "to_hash" "inspect"
    "hash" "eql?"))
