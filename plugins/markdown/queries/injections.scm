; Fenced code blocks are analysed as the language their info string names
; (```ts, ```python); a name no plugin serves is skipped.
(fenced_code_block
  (info_string (language) @injection.language)
  (code_fence_content) @injection.content)
