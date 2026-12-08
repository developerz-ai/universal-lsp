; From tree-sitter/tree-sitter-html (MIT, grammar-html in third_party/manifest.json): queries/injections.scm,
; narrowed: upstream injects JavaScript into every <script>, whatever its type.
; Injected regions are analysed by the injected language's plugin.

; <script>, <script defer>: no `type` means JavaScript.
((script_element
  (start_tag) @_tag
  (raw_text) @injection.content)
  (#not-match? @_tag "\\stype\\s*=")
  (#set! injection.language "javascript"))

; <script type="module">
((script_element
  (start_tag
    (attribute
      (attribute_name) @_attr
      (quoted_attribute_value (attribute_value) @_type)))
  (raw_text) @injection.content)
  (#eq? @_attr "type")
  (#any-of? @_type "module" "text/javascript" "application/javascript")
  (#set! injection.language "javascript"))

; <script type="application/json">, import maps, JSON-LD.
((script_element
  (start_tag
    (attribute
      (attribute_name) @_attr
      (quoted_attribute_value (attribute_value) @_type)))
  (raw_text) @injection.content)
  (#eq? @_attr "type")
  (#any-of? @_type "application/json" "application/ld+json" "importmap")
  (#set! injection.language "json"))

((style_element
  (raw_text) @injection.content)
  (#set! injection.language "css"))
