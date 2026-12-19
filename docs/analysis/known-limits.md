# Known limits of name resolution

What the reviews of the name rules (#247, tracked in #256) found and what is still
open. Each limit that has a test is pinned by one named for it in
`tests/analysis/known_limits_test.cpp` (`KnownLimits.Pinned…`): it shows what happens
today, and fails the day the limit is fixed, so the fix updates it and this page.
The ones fixed are tested in the same file and are not listed here.

## Wrong or missing answers

- **C#: a record parameter handed to a base in another file gives no property.**
  `record Item(int Id) : Base(Id)` has an `Id`, its own or `Base`'s. Which one is
  decided while `Item`'s file is extracted (`extract/csharp_records.hpp`), and only a
  base in the same file can be asked; with the base elsewhere the parameter is dropped
  and `item.Id` names nothing. The fix belongs in the resolver, which sees both files.
  Pinned: `PinnedARecordParameterHandedToABaseInAnotherFileGivesNoProperty`.

## Candidates that are not needed

- **Swift: another package's `package func` is a candidate.** The plugin reads
  `package` as `public` (`plugins/swift/plugin.lua`), so a target of another package
  still sees it, as a candidate since it is in another package. Telling the two apart
  needs a visibility the facts do not have yet, and so a cache format change.
  Pinned: `PinnedAnotherPackagesPackageFunctionIsACandidate`.

## Speed

- **C#: records in one file that hand a parameter to the same base each scan their
  siblings.** `csharp::lacks` walks every scope around the record for the base, once
  per parameter: quadratic in the records of one file. No test pins a cost; a file of
  a few thousand such records is where it would show.
- **A range request runs the injection and locals queries over the whole file**
  (`engine/src/lsp/highlight.cpp`). What it answers is right
  (`ARangeAnswersWhatTheWholeFileDoes`); only its cost grows with the file.

## Recall

Measured against SCIP on pinned revisions (`tests/corpus/scip/baseline.json`), not by
a unit test:

- C++ (`fmt`): 93.6% of the certain edges are right before adjustments (the target is
  95%), and only 22% of references are found.
- TypeScript (`hono`): 49% of definitions and 68% of references are found.
