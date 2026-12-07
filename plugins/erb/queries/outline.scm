; Document outline for ERB (Zed capture names: @item, @name): the statement
; directives (`<% if ... %>`, `<% items.each do |i| %>`), which give a view its
; structure. Output directives (`<%= ... %>`) are left out: a view is mostly them.
(directive (code) @name) @item
