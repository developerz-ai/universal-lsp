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
