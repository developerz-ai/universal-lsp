; Document outline for R (Zed capture names: @item, @name, @context).
(binary_operator
  lhs: (identifier) @name
  operator: ["<-" "="]
  rhs: (function_definition
    "function" @context)) @item

(program
  (binary_operator
    lhs: (identifier) @name
    operator: ["<-" "="]
    rhs: [(string) (float) (integer) (complex) (true) (false)]) @item)
