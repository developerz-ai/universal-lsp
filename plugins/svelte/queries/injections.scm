; From tree-sitter-grammars/tree-sitter-svelte (MIT, grammar-svelte in third_party/manifest.json):
; queries/injections.scm, rewritten so that one block is injected once (upstream
; injects JavaScript into every raw_text, TypeScript on top of it). Injected
; regions are analysed by the injected language's plugin; a `lang` no plugin
; serves (less, postcss, pug) is left alone.

; <script>, <script context="module">: no `lang` means JavaScript.
((script_element
  (start_tag) @_tag
  (raw_text) @injection.content)
  (#not-match? @_tag "\\slang\\s*=")
  (#set! injection.language "javascript"))

((script_element
  (start_tag
    (attribute
      (attribute_name) @_attr
      (quoted_attribute_value (attribute_value) @_lang)))
  (raw_text) @injection.content)
  (#eq? @_attr "lang")
  (#any-of? @_lang "js" "javascript")
  (#set! injection.language "javascript"))

((script_element
  (start_tag
    (attribute
      (attribute_name) @_attr
      (quoted_attribute_value (attribute_value) @_lang)))
  (raw_text) @injection.content)
  (#eq? @_attr "lang")
  (#any-of? @_lang "ts" "typescript")
  (#set! injection.language "typescript"))

((style_element
  (start_tag) @_tag
  (raw_text) @injection.content)
  (#not-match? @_tag "\\slang\\s*=")
  (#set! injection.language "css"))

((style_element
  (start_tag
    (attribute
      (attribute_name) @_attr
      (quoted_attribute_value (attribute_value) @injection.language)))
  (raw_text) @injection.content)
  (#eq? @_attr "lang")
  (#any-of? @injection.language "css" "scss"))

; {expression}, on:click={handler}
((expression
  (svelte_raw_text) @injection.content)
  (#set! injection.language "javascript"))

; {#if condition}, {:else if condition}
((_
  condition: (svelte_raw_text) @injection.content)
  (#set! injection.language "javascript"))

; {#each list as item}: the list. `item (key)` is a binding, not an expression.
((each_start
  identifier: (svelte_raw_text) @injection.content)
  (#set! injection.language "javascript"))

; {#key expression}
((key_start
  (svelte_raw_text) @injection.content)
  (#set! injection.language "javascript"))
