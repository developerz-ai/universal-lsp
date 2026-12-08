; From tree-sitter/tree-sitter-javascript (MIT, grammar-javascript in third_party/manifest.json).
; A tagged template is analysed as the language its tag names (sql`...`,
; css`...`, md`...`); a name no plugin serves is skipped. Shared with
; plugins/typescript and plugins/tsx.
(call_expression
  function: [
    (identifier) @injection.language
    (member_expression
      property: (property_identifier) @injection.language)
  ]
  arguments: (template_string (string_fragment) @injection.content)
  (#set! injection.combined)
  (#set! injection.include-children))
