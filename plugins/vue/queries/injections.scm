; From tree-sitter-grammars/tree-sitter-vue (MIT, grammar-vue in third_party/manifest.json):
; queries/vue/injections.scm and queries/html_tags/injections.scm, rewritten
; for the predicates the engine implements and so that one block is injected
; once. Injected regions are analysed by the injected language's plugin; a
; `lang` no plugin serves (less, pug, ...) is left alone.

; <script>, <script setup>: no `lang` means JavaScript.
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
  (#any-of? @_lang "js" "jsx" "javascript")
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

((script_element
  (start_tag
    (attribute
      (attribute_name) @_attr
      (quoted_attribute_value (attribute_value) @_lang)))
  (raw_text) @injection.content)
  (#eq? @_attr "lang")
  (#eq? @_lang "tsx")
  (#set! injection.language "tsx"))

; <style>, <style scoped>: no `lang` means CSS.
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

; {{ expression }}
((interpolation
  (raw_text) @injection.content)
  (#set! injection.language "javascript"))

; v-if="expression", v-model="ref", ... but not v-for ("item in items" is not
; an expression) nor v-slot (a binding pattern).
((directive_attribute
  (directive_name) @_directive
  (quoted_attribute_value (attribute_value) @injection.content))
  (#not-any-of? @_directive "v-for" "v-slot")
  (#set! injection.language "javascript"))

; :prop="expression", @event="handler()"; `#slot="props"` binds, so not it.
((directive_attribute
  . [":" "@"]
  (quoted_attribute_value (attribute_value) @injection.content))
  (#set! injection.language "javascript"))
