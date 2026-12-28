; From tree-sitter-grammars/tree-sitter-lua (MIT, grammar-lua in third_party/manifest.json).
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

((function_call
  name: [
    (identifier) @_cdef_identifier
    (_
      _
      (identifier) @_cdef_identifier)
  ]
  arguments: (arguments
    (string
      content: _ @injection.content
      (#set! injection.language "c"))))
  (#set! injection.text "cdef")
  (#eq? @_cdef_identifier "cdef"))
