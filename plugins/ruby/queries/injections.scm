; A heredoc is analysed as the language its delimiter names (<<~SQL, <<~RUBY,
; <<~JS); a name no plugin serves is skipped. ERB templates are a separate
; grammar the engine does not ship yet. It is a string, whatever it says: a stub that a
; test writes to a file is no class of the program.
((heredoc_body
  (heredoc_content) @injection.content
  (heredoc_end) @injection.language)
  (#set! injection.text "<<")
  (#set! injection.node "heredoc_body")
  (#set! injection.apart))
