; From tree-sitter/tree-sitter-embedded-template (MIT, grammar-erb in third_party/manifest.json): queries/injections-erb.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
;
; Combined: the directives of one file are one Ruby program (`<% if x %>` ...
; `<% end %>` only parses as a whole), and the text around them one HTML
; document. `<%# comment %>` holds a `comment`, not `code`, and is not Ruby.

((content) @injection.content
 (#set! injection.language "html")
 (#set! injection.combined))

((code) @injection.content
 (#set! injection.language "ruby")
 (#set! injection.combined))
