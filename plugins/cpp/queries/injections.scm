; From tree-sitter/tree-sitter-cpp (MIT, grammar-cpp in third_party/manifest.json).
; A raw string's delimiter names its language: R"sql(...)sql", R"lua(...)lua".
; A name no plugin serves is skipped. What it declares is of the string alone.
((raw_string_literal
  delimiter: (raw_string_delimiter) @injection.language
  (raw_string_content) @injection.content)
  (#set! injection.text "R\"")
  (#set! injection.apart))
