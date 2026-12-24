; Document outline for SCSS (Zed capture names: @item, @name, @context).
(rule_set (selectors) @name) @item

(mixin_statement
  "@mixin" @context
  (name) @name) @item

(function_statement
  "@function" @context
  (name) @name) @item

(placeholder (placeholder_selector (placeholder_name) @name)) @item

(stylesheet (declaration (variable_name) @name) @item)

(media_statement
  . "@media" @context
  . (_) @name) @item

(keyframes_statement
  "@keyframes" @context
  (keyframes_name) @name) @item
