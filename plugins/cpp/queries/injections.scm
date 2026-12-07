; From tree-sitter/tree-sitter-cpp (MIT, third_party/grammars/cpp/LICENSE).
; A raw string's delimiter names its language: R"sql(...)sql", R"lua(...)lua".
; A name no plugin serves is skipped.
(raw_string_literal
  delimiter: (raw_string_delimiter) @injection.language
  (raw_string_content) @injection.content)
