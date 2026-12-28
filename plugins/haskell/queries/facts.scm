; Extraction facts for Haskell, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

(import
  module: (module) @import.source) @import
; `import A (f)` takes `f`, and `import A hiding (f)` all but that: still a name of A. No repeat in
; the regex: a long comment may stand before the names, and some libraries recurse for each byte.
((import
  module: (module) @import.source
  names: (import_list) @import.part) @import
  (#not-match? @import "\\shiding[\\s({]"))
(import_list
  name: (import_name
    variable: (variable) @import.name)) @import.part
(import
  "hiding"
  names: (import_list
    name: (import_name
      variable: (variable) @name @reference.import)))

; Hspec: describe "..." $ do / it "..." $ ...
(apply
  function: (variable) @_f (#any-of? @_f "describe" "context")
  argument: (literal (string) @name)) @test.suite
(apply
  function: (variable) @_f (#any-of? @_f "it" "specify")
  argument: (literal (string) @name)) @test

; Environment variables: getEnv "X", lookupEnv "X" (System.Environment).
(apply
  function: (variable) @_f (#any-of? @_f "getEnv" "lookupEnv")
  argument: (literal (string) @literal.env_var))

; `a <+> b` is no use of `<+>` here (tags.scm).
(function (infix operator: (operator) @definition.implicit))
(_ name: (prefix_id (operator) @definition.implicit))
