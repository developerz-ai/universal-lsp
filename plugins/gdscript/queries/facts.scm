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

; What the engine calls by its name: what `Object` has, of every script and class, and of one that is
; built on a node, or on what may be one, what a node has. Of `_ready` the rename knows by itself
; (engine/src/index/mutation_hooks.cpp).
((function_definition . (annotations)? . "func" . name: (name) @definition.implicit)
  (#any-of? @definition.implicit
    "_get" "_set" "_get_property_list" "_validate_property" "_property_can_revert"
    "_property_get_revert" "_notification" "_to_string" "_iter_init" "_iter_next" "_iter_get"))
((function_definition . (static_keyword) "func" . name: (name) @definition.implicit)
  (#eq? @definition.implicit "_static_init"))
([
  (source
    [
      (extends_statement (_) @_base)
      (class_name_statement extends: (extends_statement (_) @_base))
    ]
    (function_definition . (annotations)? . "func" . name: (name) @definition.implicit))
  (class_definition
    extends: (extends_statement (_) @_base)
    body: (class_body
      (function_definition . (annotations)? . "func" . name: (name) @definition.implicit)))
  ]
  (#not-any-of? @_base "Object" "RefCounted" "Reference" "Resource")
  (#any-of? @definition.implicit
    "_enter_tree" "_exit_tree" "_process" "_physics_process" "_input" "_shortcut_input"
    "_unhandled_input" "_unhandled_key_input" "_get_configuration_warnings"
    "_get_configuration_warning" "_draw" "_gui_input" "_can_drop_data" "_drop_data"
    "_get_drag_data" "_get_minimum_size" "_has_point" "_make_custom_tooltip"
    "_structured_text_parser" "_input_event" "_integrate_forces" "_initialize" "_finalize"))
