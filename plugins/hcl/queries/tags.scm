; Authored here: tree-sitter-grammars/tree-sitter-hcl ships no tags.scm.
; A labelled block is named by its last label. Terraform: `variable` and
; `locals` entries are variables, `output` is a field, `module` is a module;
; any other labelled block (resource "aws_instance" "web", data, Nomad
; `job "x"`, Packer `source "t" "n"`) is a class, qualified by its type
; label when it has two (`aws_instance.web`, the way it is referred to).
; `provider` and `backend` blocks configure and define nothing.
(block
  (identifier) @_type
  . (string_lit (template_literal) @name)
  . (block_start)
  (#eq? @_type "variable")) @definition.variable

(block
  (identifier) @_type
  . (string_lit (template_literal) @name)
  . (block_start)
  (#eq? @_type "output")) @definition.field

(block
  (identifier) @_type
  . (string_lit (template_literal) @name)
  . (block_start)
  (#eq? @_type "module")) @definition.module

(block
  (identifier) @_type
  . (string_lit (template_literal) @name)
  . (block_start)
  (#not-any-of? @_type "variable" "output" "module" "provider" "backend")) @definition.class

(block
  (identifier)
  . (string_lit (template_literal) @qualifier)
  . (string_lit (template_literal) @name)
  . (block_start)) @definition.class

(block
  (identifier) @_type
  (body
    (attribute
      (identifier) @name) @definition.variable)
  (#eq? @_type "locals"))

; var.region, local.tags, module.network: the name after the namespace.
(expression
  (variable_expr (identifier) @_ns)
  . (get_attr (identifier) @name)
  (#any-of? @_ns "var" "local" "module")) @reference.read

; data.aws_ami.ubuntu
(expression
  (variable_expr (identifier) @_ns)
  . (get_attr)
  . (get_attr (identifier) @name)
  (#eq? @_ns "data")) @reference.read

; aws_instance.web: a resource type is spelled provider_type, which keeps
; `each.value` and loop variables out.
(expression
  (variable_expr (identifier) @_type)
  . (get_attr (identifier) @name)
  (#match? @_type "^[a-z][a-z0-9]*_[a-z0-9_]+$")) @reference.read
