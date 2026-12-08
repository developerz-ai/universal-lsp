; Authored here: sogaiu/tree-sitter-clojure ships no tags.scm.
; Clojure defines everything through forms, so each definition is a list whose
; head is one of the core def macros, matched by name; a def macro of the
; project's own is not recognised.

(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  .
  value: (sym_lit name: (sym_name) @name)
  (#eq? @_k "ns")) @definition.module

(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  .
  value: (sym_lit name: (sym_name) @name)
  (#any-of? @_k "defn" "defn-" "defmulti" "deftest")) @definition.function

(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  .
  value: (sym_lit name: (sym_name) @name)
  (#eq? @_k "defmethod")) @definition.method

(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  .
  value: (sym_lit name: (sym_name) @name)
  (#eq? @_k "defmacro")) @definition.macro

(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  .
  value: (sym_lit name: (sym_name) @name)
  (#eq? @_k "def")) @definition.constant

(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  .
  value: (sym_lit name: (sym_name) @name)
  (#eq? @_k "defonce")) @definition.variable

(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  .
  value: (sym_lit name: (sym_name) @name)
  (#any-of? @_k "defrecord" "deftype")) @definition.class

(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  .
  value: (sym_lit name: (sym_name) @name)
  (#any-of? @_k "defprotocol" "definterface")) @definition.interface

; Method signatures of a protocol and method bodies of a record, type, reify
; or extend form: (name [args] ...) directly inside it.
(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  value: (list_lit
    .
    value: (sym_lit name: (sym_name) @name)
    .
    value: (vec_lit)) @definition.method
  (#any-of? @_k "defprotocol" "definterface" "defrecord" "deftype" "reify" "extend-type" "extend-protocol"))

; letfn [(name [args] ...)].
(list_lit
  .
  value: (sym_lit name: (sym_name) @_k)
  .
  value: (vec_lit
    value: (list_lit
      .
      value: (sym_lit name: (sym_name) @name)) @definition.function)
  (#eq? @_k "letfn"))

; Calls: the head symbol of a list. Special forms and the def macros above are
; not calls; a dotted head is a namespace, a class or Java interop. A quoted
; list of symbols reads as a call too: the grammar does not tell data from code.
(list_lit
  .
  value: (sym_lit name: (sym_name) @name)
  (#not-any-of? @name "ns" "def" "defn" "defn-" "defmacro" "defmulti" "defmethod" "defonce" "defrecord" "deftype" "defprotocol" "definterface" "deftest" "let" "letfn" "fn" "loop" "recur" "if" "do" "quote" "var" "throw" "try" "catch" "finally" "new" "set!")
  (#not-match? @name "[.]")) @reference.call
