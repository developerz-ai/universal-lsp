; Document outline for Ruby (Zed capture names: @item, @name, @context).
(class
  "class" @context
  name: (_) @name) @item

(singleton_class
  "class" @context
  "<<" @context
  value: (self) @name) @item

(module
  "module" @context
  name: (_) @name) @item

(method
  "def" @context
  name: (_) @name) @item

(singleton_method
  "def" @context
  object: (_) @context
  "." @context
  name: (_) @name) @item

(assignment
  left: (constant) @name) @item

; RSpec / minitest-spec groups and examples.
(call
  method: (identifier) @context (#any-of? @context "describe" "context" "it" "specify" "test"
    "should")
  arguments: (argument_list . [(string) (constant) (scope_resolution)] @name)) @item
