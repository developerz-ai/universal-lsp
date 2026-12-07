; A heredoc is analysed as the language its delimiter names (<<~SQL, <<~RUBY,
; <<~JS); a name no plugin serves is skipped. ERB templates are a separate
; grammar the engine does not ship yet.
(heredoc_body
  (heredoc_content) @injection.content
  (heredoc_end) @injection.language)
