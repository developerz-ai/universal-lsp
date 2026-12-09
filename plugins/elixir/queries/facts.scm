; Extraction facts for Elixir, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; alias / import / require / use name a module, not a file: recorded, and
; left unresolved (the module-to-file mapping is Mix's).
(call
  target: (identifier) @_k (#any-of? @_k "alias" "import" "require" "use")
  (arguments . (alias) @import.source)) @import

; ExUnit: describe "..." do / test "..." do.
(call
  target: (identifier) @_k (#eq? @_k "describe")
  (arguments . (string (quoted_content) @name))
  (do_block)) @test.suite
(call
  target: (identifier) @_k (#eq? @_k "test")
  (arguments . (string (quoted_content) @name))) @test

; Environment variables: System.get_env("X"), System.fetch_env!("X").
(call
  target: (dot
    left: (alias) @_m (#eq? @_m "System")
    right: (identifier) @_f (#any-of? @_f "get_env" "fetch_env" "fetch_env!"))
  (arguments . (string) @literal.env_var))

; defimpl Proto, for: Type do def f ... end defines f in module Proto.Type,
; wherever the defimpl sits (absolute, not under an enclosing defmodule).
(call
  target: (identifier) @_k (#eq? @_k "defimpl")
  (arguments
    . (alias) @qualifier.absolute
    (keywords
      (pair key: (keyword) @_f (#eq? @_f "for: ") value: (alias) @qualifier.absolute)))
  (do_block
    (call
      target: (identifier) @_d (#any-of? @_d "def" "defp")
      (arguments
        [
          (identifier) @name
          (call target: (identifier) @name)
          (binary_operator left: (call target: (identifier) @name) operator: "when")
        ])) @definition.function))
; `for: [A, B]` defines one module per type, but one function node holds one
; name: it is owned by the list as written, Proto.[A, B].f, never by the
; protocol alone.
(call
  target: (identifier) @_k (#eq? @_k "defimpl")
  (arguments
    . (alias) @qualifier.absolute
    (keywords
      (pair key: (keyword) @_f (#eq? @_f "for: ") value: (list) @qualifier.absolute)))
  (do_block
    (call
      target: (identifier) @_d (#any-of? @_d "def" "defp")
      (arguments
        [
          (identifier) @name
          (call target: (identifier) @name)
          (binary_operator left: (call target: (identifier) @name) operator: "when")
        ])) @definition.function))
; Without `for:` (inside the implementing module) the module is
; Proto.<Enclosing>: the enclosing alias is joined last, after the protocol.
(call
  target: (identifier) @_m (#eq? @_m "defmodule")
  (arguments . (alias) @qualifier.last)
  (do_block
    (call
      target: (identifier) @_k (#eq? @_k "defimpl")
      (arguments . (alias) @qualifier.absolute .)
      (do_block
        (call
          target: (identifier) @_d (#any-of? @_d "def" "defp")
          (arguments
            [
              (identifier) @name
              (call target: (identifier) @name)
              (binary_operator left: (call target: (identifier) @name) operator: "when")
            ])) @definition.function))))

; Routes. Phoenix: get "/users/:id", UserController, :show.
(call
  target: (identifier) @_v
    (#any-of? @_v "get" "post" "put" "patch" "delete" "options" "head" "resources" "live"
                  "forward")
  (arguments . (string) @literal.route . (alias)))

; SQL table names: Ecto `schema "users" do`.
(call
  target: (identifier) @_s (#eq? @_s "schema")
  (arguments . (string) @literal.sql_table)
  (do_block))
