; `use("x")` imports x, resolved by plugin.lua's resolvers (its callback for "@x").
(function_call
  name: (identifier) @_use (#eq? @_use "use")
  arguments: (arguments . (string content: (string_content) @import.source))) @import

(function_call
  name: (identifier) @name (#not-eq? @name "use")) @reference.call
