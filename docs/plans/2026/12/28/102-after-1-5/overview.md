# 102 — What 1.5 measured and left

## Goal

The work that 1.5 found, with the number that says what it is worth, so that the next round starts from
evidence. Each row is one workstream of a [large work](../../../../../standards/large-work.md); take the first ones,
not all.

## Wrong answers first

| What                                                                | Measured at 1.5                                                                                          | Where it is described                                                                 |
| ------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------- |
| TypeScript: certain and wrong                                       | vscode 1,116 of 962,000: type guards that narrow nothing 234, `declare global` across packages 319       | [known-limits.md](../../../../../analysis/known-limits.md), no test pins them yet     |
| TypeScript: the name of a function expression is seen outside it    | 148 in vscode, and 44 `const` functions inside a callback                                                | the same section                                                                      |
| Type names taken for a class                                        | certain and wrong: Swift in an extension of a generic type, Java and Kotlin in an object without a class | [101, slice 04](../101-proven-overloads-and-twins/04-type-names-taken-for-a-class.md) |
| Python: a rename from a property's setter leaves `@x.setter` behind | also in 1.4.0; also two bases that both assign, a mixin that only reads                                  | known-limits.md                                                                       |

## Time

| What                                          | Measured at 1.5                                                | Where                                                                                              |
| --------------------------------------------- | -------------------------------------------------------------- | -------------------------------------------------------------------------------------------------- |
| A pull resolves files that did not have to be | django 2,034 for 105, laravel 2,393 for 379, okhttp 602 for 60 | [ADR 0035](../../../../../architecture/decisions/0035-a-definition-resolves-again-not-its-file.md) |

Decided on 2026-12-28 and not to be done, each where [performance.md](../../../../../engine/performance.md) treats
it: a cursor that is bounded in a long chain of calls, and to parse ahead in `explore`.

## More that is proven

| What                                                                                                                               | Measured at 1.5                                                                                                                                        |
| ---------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Overloads and twins                                                                                                                | [101](../101-proven-overloads-and-twins/overview.md)                                                                                                   |
| TypeScript: a key of an object literal, the result of `get(IService)`, a parameter of a callback given to a project's own function | vscode 133,771, about 27,000 and 9,743 uses that are not certain; excalidraw 20,160 of the first                                                       |
| Ruby: factories. A test is tied to the class its factory makes                                                                     | written, five tests red: a factory is expected to be a `section`, a `let` loses its type after a factory is edited, no handle for `factories.rb::till` |
| Ruby on Rails: `has_many :lines` is a method `Order#lines` that gives its class                                                    | used outside their model 571, 2,560, 4,357 and 1,442 times in lobsters, mastodon, chatwoot and redmine                                                 |

## The repository

- CodeQL for C++ takes 55 minutes on a runner of 4 processors: a weekly workflow, not a check of a pull request.
- A repository that is deleted and put back is found again on Linux; macOS and Windows were not tried (#519).
- `affected` lists every test file of django for 114 of 120 functions, for guesses on names like `register` and
  `handle`; `--sure` lists about 30.
- `bin/dev tsan` over all tests is 32 minutes on a runner, with Clang 21. Four of 9,922 failed, and are marked since
  ([testing.md](../../../../../standards/testing.md)). `graph_lite_op_sequence_alloc_test` is left out of it: Clang's
  static runtime has an `operator new` of its own beside that suite's (`-shared-libsan` is the first thing to try).
