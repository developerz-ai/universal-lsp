; Extraction facts for Perl, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; use Foo::Bar; a lowercase name is a pragma (strict, warnings, constant).
(use_statement
  module: (package) @import.source (#match? @import.source "^[A-Z]")) @import

; require "path/file.pl";
(require_expression
  [
    (string_literal content: (string_content) @import.source)
    (interpolated_string_literal content: (string_content) @import.source)
  ]) @import

; Test::More: subtest 'name' => sub { ... };
(ambiguous_function_call_expression
  function: (function) @_f (#eq? @_f "subtest")
  arguments: (list_expression
    .
    [
      (string_literal content: (string_content) @name)
      (interpolated_string_literal content: (string_content) @name)
    ])) @test

; Environment variables: $ENV{X}, $ENV{'X'}.
(hash_element_expression
  hash: (container_variable (varname) @_e (#eq? @_e "ENV"))
  key: [
    (autoquoted_bareword)
    (string_literal)
    (interpolated_string_literal)
  ] @literal.env_var)

; `use Till` runs `import`, an object that goes `DESTROY`, a call that nothing answers `AUTOLOAD`.
([(subroutine_declaration_statement name: (bareword) @definition.implicit)
  (method_declaration_statement name: (bareword) @definition.implicit)]
  (#any-of? @definition.implicit "import" "unimport" "DESTROY" "AUTOLOAD"))
