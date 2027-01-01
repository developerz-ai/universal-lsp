; Extraction facts for Dart, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; import 'src/money.dart'; export 'src/money.dart';
(library_import
  (import_specification
    (configurable_uri (uri (string_literal) @import.source)))) @import
(library_export
  (configurable_uri (uri (string_literal) @import.source))) @import

; package:test / flutter_test: group('name', () { test('name', () { ... }); }).
(expression_statement
  .
  (identifier) @_f (#any-of? @_f "test" "testWidgets")
  .
  (selector (argument_part (arguments . (argument (string_literal) @name))))) @test
(expression_statement
  .
  (identifier) @_f (#eq? @_f "group")
  .
  (selector (argument_part (arguments . (argument (string_literal) @name))))) @test.suite

; Environment variables: Platform.environment['X'].
((identifier) @_p (#eq? @_p "Platform")
  .
  (selector (unconditional_assignable_selector (identifier) @_e (#eq? @_e "environment")))
  .
  (selector (unconditional_assignable_selector (index_selector (string_literal) @literal.env_var))))

; A program starts with it; one of a library that takes what no program is given does not compile.
(program
  (function_signature name: (identifier) @definition.implicit)
  (#eq? @definition.implicit "main"))
