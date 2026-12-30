; Extraction facts for GDScript, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; const Bullet = preload("res://weapons/bullet.gd"), var x = load("res://x.gd"),
; extends "res://base.gd". A preload/load that is not bound to a name is left
; out.
(const_statement
  name: (name) @import.name
  value: (call
    .
    (identifier) @_f (#any-of? @_f "preload" "load")
    arguments: (arguments . (string) @import.source))) @import
(variable_statement
  name: (name) @import.name
  value: (call
    .
    (identifier) @_f (#any-of? @_f "preload" "load")
    arguments: (arguments . (string) @import.source))) @import
(extends_statement (string) @import.source) @import

; Environment variables: OS.get_environment("X"), OS.has_environment("X").
(attribute
  .
  (identifier) @_os (#eq? @_os "OS")
  .
  (attribute_call
    .
    (identifier) @_g (#any-of? @_g "get_environment" "has_environment")
    arguments: (arguments . (string) @literal.env_var)))

; A script is a class, which `Till.new()` makes one of.
(source (constructor_definition "_init" @definition.implicit))
