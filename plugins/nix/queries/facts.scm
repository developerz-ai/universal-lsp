; Extraction facts for Nix, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; import ./lib/common.nix, and callPackage ./pkg.nix { } (which imports its
; first argument). A path with an interpolation, `<nixpkgs>` and a computed
; argument stay unknown.
(apply_expression
  function: (variable_expression
    name: (identifier) @_f)
  argument: (path_expression
    . (path_fragment) @import.source .)
  (#any-of? @_f "import" "callPackage")) @import

(apply_expression
  function: (select_expression
    attrpath: (attrpath
      attr: (identifier) @_f .))
  argument: (path_expression
    . (path_fragment) @import.source .)
  (#eq? @_f "callPackage")) @import

; Environment variables: builtins.getEnv "HOME".
(apply_expression
  function: (select_expression
    expression: (variable_expression
      name: (identifier) @_b)
    attrpath: (attrpath
      . attr: (identifier) @_g .))
  argument: (string_expression
    . (string_fragment) .) @literal.env_var
  (#eq? @_b "builtins")
  (#eq? @_g "getEnv"))
