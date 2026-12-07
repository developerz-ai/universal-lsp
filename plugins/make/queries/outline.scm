; Document outline for Make (Zed capture names: @item, @name, @context).
(rule
  (targets) @name) @item

(variable_assignment
  name: (word) @name) @item

(define_directive
  "define" @context
  name: (word) @name) @item
