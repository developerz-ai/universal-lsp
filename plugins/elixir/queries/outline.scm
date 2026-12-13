; Document outline for Elixir (Zed capture names: @item, @name, @context).
(call
  target: (identifier) @context
  (arguments . (alias) @name)
  (#any-of? @context "defmodule" "defprotocol" "defimpl")) @item

(call
  target: (identifier) @context
  (arguments
    [
      (identifier) @name
      (call target: (identifier) @name)
      (binary_operator
        left: (call target: (identifier) @name)
        operator: "when")
    ])
  (#any-of? @context "def" "defp" "defdelegate" "defn" "defnp" "defmacro" "defmacrop" "defguard" "defguardp")) @item

; Types and callbacks: @type t :: ..., @callback price(order) :: integer.
(unary_operator
  operator: "@"
  operand: (call
    target: (identifier) @context
      (#any-of? @context "type" "typep" "opaque" "callback" "macrocallback")
    (arguments
      [
        (binary_operator
          left: [(identifier) @name (call target: (identifier) @name)]
          operator: "::")
        (binary_operator
          left: (binary_operator
            left: (call target: (identifier) @name)
            operator: "::")
          operator: "when")
      ]))) @item
