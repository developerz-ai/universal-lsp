# Issue 562 mutation evidence

## PR 568 review regressions

The inherited Swift conformance regression reproduced applied renames and deletes
of `Till.description` through `protocol Named: CustomStringConvertible`, in one
file and across files. Renaming into `description` and an unknown external
supertype also applied. The new tests failed before the repair, while the unrelated
owner control passed (`tmp/dz/swift-red.log`). Both local and workspace hook guards
now treat any owner supertype as potentially requiring `description`, including
indirect extension conformance. This deliberately refuses even a harmless protocol
until its transitive requirements can be ruled out; plain types remain editable.
The seven regressions and controls join the rehearsal inventory.
`bin/dev test '^engine_mcp_mutation_test\.'` passed all 110 tests after the repair
(`tmp/dz/swift-green.log`), checking diagnostic previews, unchanged-byte apply
refusals and exact ordinary edits. Sanitizers were not run in this round.

The review-round tests reproduced applied renames and deletes of Java `readObject`
through an indirectly Serializable interface and Swift `description` with conformance
in another file. Renaming into either hook also applied. The zero-parse-budget Swift
control failed because ordinary symbols entered the evidence parser. The same-file
Swift extension case already refused and remains pinned.

The repair treats any Java superinterface as possibly Serializable and checks indexed
Swift conformance evidence across the workspace before edits, including destination
names. An ownerless conformance or changed Swift evidence cannot prove safety and
refuses conservatively. Swift wrapper checks remain textual, and Swift subjects no
longer consume the evidence parser budget.

`bin/dev test '^engine_mcp_mutation_test\.'` passed 103 tests, including the rehearsal
matrix, in this round. Logs: `tmp/dz/review-red.log` and `tmp/dz/review-green.log`.
The zero-budget control proves no Swift evidence parsing is required without a large
fixture. Sanitizers and the full repository suite were not run in this round.

## Retained pre-repair results

The mutation-enabled dev build in run `run_917360af0fb449359b54279600727098` ran
`ulsp_18_mutation_safety` at 08:26 UTC on December 31, 2026. The retained transcript is
`build/dev/Testing/Temporary/LastTest.log`, lines 3 to 1811. It records 60 passed tests and
includes diagnostic text, MCP before and after bytes (or confirmation that every file matched),
and LSP responses and saved bytes. The transcript identifies the run, not a commit SHA.

These results precede the parsed-signature repair. MCP case names omit the `MutationSafety.`
prefix. Refused means apply returned a diagnostic and did not change bytes. Exact means the
applied edit matched the asserted workspace bytes.

- Rename and delete refused: `GodotReady`, `ElixirInit`, `ElixirHandleCall`, `ErlangInit`,
  `ErlangHandleCall`, `HaskellInstanceMethod`, `SwiftDescription`, `RPrintMethod`, `ZigBuild`,
  `JavaReadObject` (lines 15 to 600).
- Rename refused, delete not tested: `GodotReadyDestination`, `ElixirInitDestination`,
  `ErlangHandleCallDestination`, `SwiftInitDestination`, `JavaReadObjectDestination`,
  `TypescriptConstructorDestination` (lines 41 to 670), and `GoPackageCollision` (705 to 718).
- Rename exact, delete not tested: `GodotOrdinaryReady`, `ElixirOrdinaryInit`,
  `ErlangOrdinaryHandleCall`, `HaskellOrdinaryShow`, `SwiftOrdinaryDescription`,
  `ROrdinaryPrintSpelling`, `ZigOrdinaryBuild`, `JavaOrdinaryReadObject`,
  `TypescriptOrdinaryConstructorDestination` (lines 55 to 704), `GoOtherPackage` (719 to 756),
  `UnrelatedGlobalAugmentationMember` (955 to 988), and `UnrelatedTokenPaste` (1713 to 1750).
- `GoExportLoss`: rename refused because it would hide an export; delete refused because it
  would leave a use (lines 757 to 798).
- Rename and delete refused: `QualifiedAttribute`, `GenericAttribute`, `GdscriptOverride`,
  `ObjcMessage`, `GlobalAugmentation`, `GlobalAugmentationMember` (lines 799 to 954),
  `ElixirSpecAlias` and `ElixirMacroAlias` (989 to 1040).
- Rename refused for unproven uses and delete refused for leftover uses: `DartExtension`,
  `GraphqlExtension`, `ClojureExtendType`, `CppSpecialization` (lines 1041 to 1298).
- Rename and delete refused: `IncludedCStatic`, `IncludedCStaticFromCpp`, `TokenPaste`,
  `MacroMember` (lines 1299 to 1402); `SwiftProjection`, `SwiftBacking`, `SwiftState`,
  `SwiftBinding` (1403 to 1506); `PythonStub`, `PythonEntryPoint`, `PythonPatch`, `PythonCast`,
  `PythonBound` (1507 to 1636).
- `UnrelatedPythonStubAndString`: rename and delete were both exact (lines 1637 to 1712).
- LSP: `RefusesSavedRuntimeHook`, `ChecksDestinationInOpenClass`, and `RefusesPythonEntryPoint`
  returned diagnostics and no WorkspaceEdit (lines 1754 to 1799). `OrdinaryMethodReturnsExactEdit`
  returned the exact WorkspaceEdit and left the saved bytes unchanged (1778 to 1789).

## Missing comparison

The independent verifier reported applied MCP renames for `_ready( )` to `setup` and for
`load` to `readObject` with a multiline `ObjectInputStream` parameter, and applied deletes for
both formatted hooks. Those reports describe the mutation-enabled build before this repair,
not the clean base. The raw probe transcripts and clean-base mutation matrix were not found.
The review repair ran 95 mutation tests successfully in the current checkout. The verbose
rehearsal transcript is `tmp/dz/final-matrix.log`: spaced GDScript source and destination cases
(714 to 753) and multiline Java source and destination cases (934 to 973) refuse previews and
apply requests without changing bytes. The source cases also exercise delete. The matrix now
includes these formatting variants, inherited Java serialization, multiline Swift conformance,
spaced R functions, cross-file Swift projections, Unicode Go export loss and evidence budgets.
Hard blockers require a diagnostic preview without a diff; the retained soft refusals require
their existing diagnostic preview and an unchanged-byte apply refusal.

R dotted destination names are rejected by MCP's identifier validation before mutation planning;
the R destination signature controls exercise the shared hook guard directly, not a write.
The earlier 60-case pass and this rehearsal cannot establish a clean-base to fixed conversion
or prove which cases were already safe on the clean base. Sanitizers and the clean-base comparison
remain unproven in this review round.

To complete the comparison, run
`ctest --test-dir <configured-build> --no-tests=error -V -R '^engine_mcp_mutation_test\.ulsp_18_mutation_safety$'`.
The rehearsal now uses its binary's suite prefix so CI runs it on the shard that builds it.
Use the same fixture sources and names against the clean committed base and the repaired build.
Preserve both verbose outputs, including failed assertions on the base. Use the named inventory
in `tests/engine/mcp/CMakeLists.txt` to match the implementation revision, outcome, diagnostic and
transcript location for each operation. Distinguish exact edits, unchanged-byte refusals, unsafe
partial writes and setup failures. A missing subject or wrong selector is not a refusal.
