; Extraction facts for HTML, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; <script src="js/app.js">
(script_element
  (start_tag
    (attribute
      (attribute_name) @_attr (#eq? @_attr "src")
      (quoted_attribute_value (attribute_value) @import.source)))) @import

; <link rel="stylesheet" href="css/site.css">, either attribute first.
(element
  (_
    (tag_name) @_tag (#eq? @_tag "link")
    (attribute
      (attribute_name) @_rel (#eq? @_rel "rel")
      (quoted_attribute_value (attribute_value) @_kind (#eq? @_kind "stylesheet")))
    (attribute
      (attribute_name) @_href (#eq? @_href "href")
      (quoted_attribute_value (attribute_value) @import.source)))) @import
(element
  (_
    (tag_name) @_tag (#eq? @_tag "link")
    (attribute
      (attribute_name) @_href (#eq? @_href "href")
      (quoted_attribute_value (attribute_value) @import.source))
    (attribute
      (attribute_name) @_rel (#eq? @_rel "rel")
      (quoted_attribute_value (attribute_value) @_kind (#eq? @_kind "stylesheet"))))) @import
