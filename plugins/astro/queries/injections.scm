; From virchau13/tree-sitter-astro (MIT, grammar-astro in third_party/manifest.json):
; queries/injections.scm, narrowed. Injected regions are analysed by the
; injected language's plugin.

; --- frontmatter ---
((frontmatter
  (frontmatter_js_block) @injection.content)
  (#set! injection.language "typescript"))

; attr={expression}
((attribute_interpolation
  (attribute_js_expr) @injection.content)
  (#set! injection.language "typescript"))

; {expression}. Upstream injects every text piece of an interpolation; one that
; holds markup ({list.map((x) => <li>{x}</li>)}) is split around its elements
; into pieces that are not expressions, so only an undivided one is injected.
((html_interpolation
  . (permissible_text) @injection.content .)
  (#set! injection.language "typescript"))

; Astro compiles <script> as TypeScript.
((script_element
  (raw_text) @injection.content)
  (#set! injection.language "typescript"))

; <style>: no `lang` means CSS.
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
