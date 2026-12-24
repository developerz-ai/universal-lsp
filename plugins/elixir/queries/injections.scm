; A template in the function that renders it: ~H"""<.card>...""", LiveView's older ~L. The
; components it calls are calls of that function (plugins/heex/queries/tags.scm).
((sigil
  (sigil_name) @_name
  (quoted_content) @injection.content)
  (#any-of? @_name "H" "L")
  (#set! injection.text "~H|~L")
  (#set! injection.language "heex"))
