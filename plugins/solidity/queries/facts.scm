; Extraction facts for Solidity, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; import "./Ownable.sol"; import {Math, Rates as Fees} from "./lib/Math.sol";
; A comment may stand between any two words of it.
(import_directive source: (string) @import.source) @import
(import_directive
  import_name: (identifier) @import.name
  . (comment)* . ["," "}" "from"]) @import
(import_directive
  import_name: (identifier) @name @reference.import
  . (comment)* . "as"
  . (comment)* . alias: (identifier) @import.name) @import

; Foundry: a test* function of a *Test contract.
(contract_declaration
  name: (identifier) @_c (#match? @_c "Test$")
  body: (contract_body
    (function_definition
      name: (identifier) @name (#match? @name "^test")) @test))

; Environment variables (Foundry cheatcodes): vm.envUint("X"), vm.envOr("X", d).
(call_expression
  function: (expression
    (member_expression
      object: (identifier) @_vm (#eq? @_vm "vm")
      property: (identifier) @_e (#match? @_e "^env[A-Z]")))
  .
  (call_argument (expression (string_literal (string) @literal.env_var))))
