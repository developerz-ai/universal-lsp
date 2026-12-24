; From phoenixframework/tree-sitter-heex (MIT, grammar-heex in third_party/manifest.json): queries/injections.scm,
; the Elixir of it. Copied so the plugin is self-contained; keep in step with the grammar pin.
;
; `<%= if x do %> ... <% end %>` is one program in several directives, so those are combined.
((directive
  [
    (partial_expression_value)
    (ending_expression_value)
  ] @injection.content)
  (#set! injection.language "elixir")
  (#set! injection.combined))

((directive
  (expression_value) @injection.content)
  (#set! injection.language "elixir"))

; <.card total={sum(@items)}>, {@name}
((expression
  (expression_value) @injection.content)
  (#set! injection.language "elixir"))
