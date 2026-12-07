; Authored here: tree-sitter-markdown ships no tags.scm upstream. Headings are the
; document's named sections (third_party/manifest.json points here).
(atx_heading
  (inline) @name) @definition.section

(setext_heading
  (paragraph
    (inline) @name)) @definition.section
