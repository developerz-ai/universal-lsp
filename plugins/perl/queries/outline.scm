; Document outline for Perl (Zed capture names: @item, @name, @context).
(package_statement
  "package" @context
  name: (package) @name) @item

(class_statement
  "class" @context
  name: (package) @name) @item

(subroutine_declaration_statement
  "sub" @context
  name: (bareword) @name) @item

(method_declaration_statement
  "method" @context
  name: (bareword) @name) @item
