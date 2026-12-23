; Extraction facts for YAML, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; `defaults: &defaults`: one name for the document, which `*defaults` reads. The anchor
; is its key (extract/collector_defs.cpp).
((block_mapping_pair
  key: (flow_node (plain_scalar (string_scalar) @name))
  value: [
    (block_node (anchor (anchor_name) @_anchor))
    (flow_node (anchor (anchor_name) @_anchor))]) @definition.variable
  (#eq? @name @_anchor))

; Environment variables set by an `env:` / `environment:` mapping (GitHub
; Actions, Compose, GitLab CI `variables:`). Upper-case names only: the same
; keys hold other things elsewhere (ESLint `env: { browser: true }`).
(block_mapping_pair
  key: (flow_node (plain_scalar (string_scalar) @_key))
  value: (block_node
    (block_mapping
      (block_mapping_pair
        key: (flow_node (plain_scalar (string_scalar) @literal.env_var)))))
  (#any-of? @_key "env" "environment" "variables")
  (#match? @literal.env_var "^[A-Z][A-Z0-9_]*$"))
