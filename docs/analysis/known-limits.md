# Known limits of name resolution

What the reviews of the name rules (#247, tracked in #256) found and what is
still open, each with the reason it stays. The limits fixed are tested in
`tests/analysis/known_limits_test.cpp`, each by a test named for it, and are
not listed here. A test named below pins what happens today; it fails the day
the behaviour changes, so that change updates it and this page.

## Answers that are right, with a definition too many

- **C#: a record parameter with a base class is a definition of the record
  even when a base has the property.** `record Item(int Id) : Base(Id)` has an
  `Id`: its own, or `Base`'s when `Base` (or a base of it) has an accessible
  instance one. Which `Base` that is depends on namespaces, `using` aliases and
  other files, so extraction never decides it: any parameter of a record with a
  base class (`: Base(...)`) keeps `Item.Id`, marked `handed`
  (`extract/csharp_records.cpp`); the resolver binds `Base` as C# does and asks
  it first (`Lookup::find_member`), so an edge goes to `Base.Id` when that is
  public, protected or internal, and to `Item.Id` otherwise. The definition
  itself stays: the outline, `search` and `relations Item` list `Item.Id` beside
  the base's. Dropping it would need the facts of one file to change with
  another's, which per-file caching rules out. A bare `: Base` (no arguments) may
  name an interface, so it is not read as a base class. Pinned:
  `ARecordParameterHandedToABaseInAnotherFileIsAskedOfThatBase`,
  `resolve_csharp_records_test.cpp`.

- **Java, Kotlin: a field an unindexed base may declare is not seen.**
  `Repo.create()` names the class `Repo` only where no variable `Repo` is in scope.
  Locals, fields, indexed bases and Java static imports are checked
  (`resolve/variable_receivers.cpp`); a base outside the index, or a Java
  `import static lib.Holder.*` of one, may declare a field `Repo` nothing here can
  see, and the call is still read as the class's.
  Pinned: `PinnedAFieldAnExternalBaseMayDeclareIsNotSeen`.
- **Java: case labels over a nested enum a method returns are candidates.** Tier 3
  does not carry a nested type's name across files (`State state()`), so
  `switch (lamp.state()) { case ON -> }` is no certain `Lamp.State.ON`.
  Pinned: `PinnedJavaLabelsOverANestedEnumAMethodReturnsAreCandidates`.
- **Python: a classmethod of an imported class types nothing.** `made =
  Repo.create()` gives `made` no type, so `made.cached().put()` stays a candidate set.
  Pinned: `PinnedAPythonClassmethodOfAnImportedClassTypesNothing`.

## Writes

- **Swift: a mutating call on a property is a write only where the standard
  library's value type is proven.** `self.lines.append(l)` writes `lines` when
  Tier 3 proves the receiver an `Array` (`[T]`), `Set`, `Dictionary` (`[K: V]`
  too) or `String` and the plugin's `types.mutating` lists the method
  (`types/annotate.cpp`). A workspace struct's `mutating func` is not told from
  another (no modifier says it), and a bare `lines.append(l)` has no reference
  to mark: the first is a read, the second no edge. An extension that gives one
  of those types a non-mutating method of a listed name (`func append(to:)`)
  would be taken as mutating. Pinned: `AWorkspaceMutatingMethodIsARead`,
  `AnUnprovenCallLeavesTheRead`, `resolve_swift_values_test.cpp`.
- **Swift: a subscript assignment writes the property unless its type is a
  class this file declares.** `self.lines[0] = l` writes `lines` (arrays and
  dictionaries are values: `queries/facts.scm`). Where Tier 3 proves the
  property of a class declared in the same file, the subscript's setter runs on
  the object and the property is read (`types/annotate.cpp`,
  `ASubscriptOfAProvenClassIsARead`). A class of another file, or of a library
  (`NSMutableDictionary`), is no type extraction can tell from a struct, since
  each file is extracted alone: that subscript set stays a write. Pinned:
  `ASubscriptOfAnUnprovenTypeIsAWrite`.
- **Swift: a file type named as a standard value type proves neither.** Tier 3
  names `[Int]` `Array`, as it does a `class Array` of the same file: beside
  such a type no `Array` site is proven either, so `self.lines[0] = l` stays a
  write and `self.lines.append(l)` a read. Pinned:
  `AFileClassNamedLikeAValueTypeProvesNothing`.
- **No value-type element writes elsewhere.** PHP's are writes (arrays are
  values). Go, Rust, C and C++ record no field reads or writes at all; in C#,
  Java, Kotlin, JavaScript, Python and Ruby an element write goes through a
  reference and writes no field.

## Speed

- **A range request runs the locals and injection queries over the whole
  file** (`engine/src/lsp/highlight.cpp`). The highlight query itself is run
  over the range. A name in the range may be declared anywhere in a scope
  around it, and a combined injection gathers its ranges from the whole file,
  so neither can be cut to the range without giving a different answer. The
  cost is linear in the file, once per request. Measured on a debug build under
  load, a 200-byte range of a Ruby file of 1 000 / 2 000 / 4 000 / 8 000
  methods: 45 / 92 / 189 / 414 ms (the whole file: 0.4–1.9 s); Python, whose
  highlights use no locals, 0.4 ms at every size. Answers are right
  (`ARangeAnswersWhatTheWholeFileDoes`); a range far into a long file is
  checked against the whole file's answer and bounded in time by
  `Highlight.ARangeOfALongFileCostsOneReadOfTheFile`.

## Recall

Measured against SCIP on pinned revisions (`bin/qa scip`, gated on
`tests/corpus/scip/baseline.json`), not by a unit test. What is missing is
whole classes of symbols ulsp does not list or resolve, not single bugs.
Measured 2026-12-20 on a dev build of this branch (`bin/qa scip <repo> --explain`):

- **C++ (`fmt`)**: certain edges 93.3% right raw, 96.4% adjusted (the target,
  95%, is met adjusted only); definitions 65.6% found, references 26.1%. The
  largest reference misses (namespaces, functions and types "target indexed,
  no answer") are at macro uses such as gtest's `EXPECT_EQ`: SCIP records what
  the expansion names at the macro's line, and ulsp runs no preprocessor. 833
  of the missing definitions are SCIP's `other`, the macros themselves
  (`#define FMT_BEGIN_EXPORT`), 208 a file's own namespace symbol.
- **TypeScript (`hono`)**: definitions 49.5% found, references 68.0%. Of the
  2 439 definitions not listed, 1 568 are members of object and type literals
  (`{ Stringify: 1 }`, `type Opts = { buffer?: … }`), 290 parameters and 223
  type parameters (taken out of the symbol table on purpose, #230), 282 a
  file's module symbol. The largest go-to-definition miss (172) is a guess
  among several same-named members where SCIP has the type. Listing literal
  members is a plugin and resolver change (they would become member targets),
  not a fix to a single rule.
