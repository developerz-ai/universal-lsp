; Document outline for Haskell (Zed capture names: @item, @name, @context).
(data_type
  "data" @context
  name: (name) @name) @item

(newtype
  "newtype" @context
  name: (name) @name) @item

(type_synonym
  "type" @context
  name: (name) @name) @item

(class
  "class" @context
  name: (name) @name) @item

(instance
  "instance" @context
  name: (name) @name
  patterns: (_)? @name) @item

(declarations
  [
    (function
      name: (variable) @name)
    (bind
      name: (variable) @name)
  ] @item)
