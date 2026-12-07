; Document outline for CSS (Zed capture names: @item, @name, @context).
(rule_set (selectors) @name) @item

(media_statement
  . "@media" @context
  . (_) @name) @item

(keyframes_statement
  "@keyframes" @context
  (keyframes_name) @name) @item
