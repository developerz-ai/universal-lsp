; From tree-sitter-grammars/tree-sitter-lua (MIT, third_party/grammars/lua/LICENSE).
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
  (#eq? @_cdef_identifier "cdef"))
