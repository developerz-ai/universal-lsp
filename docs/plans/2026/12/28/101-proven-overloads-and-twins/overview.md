# 101 — Overloads and twins: guesses that can be proven

## Goal

In Java, Kotlin, C#, Swift and C++ a call that is open only between definitions of one class
becomes certain where the code says which one is meant. A wrong certain edge is worse than ten
missing ones: each slice names what must stay a guess.

## Context (at `257be69f`, 1.4.0; nothing of the slices is built)

Calls that are open only between overloads of one name in one file, read from `ulsp export --jsonl`
(a caller and a name count once):

| Project         | Such calls | Certain calls |
| --------------- | ---------- | ------------- |
| okhttp          | 1 311      | 16 790        |
| gson            | 1 612      | 4 507         |
| javapoet        | 655        | 1 194         |
| Polly           | 1 270      | 1 679         |
| Newtonsoft.Json | 2 591      | 6 480         |
| serilog         | 1 379      | 3 158         |
| alamofire       | 573        | 4 185         |
| fmt             | 1 281      | 6 903         |

This is the upper bound of slice 01, not its gain: how many of them argument types settle is not
measured. Slice 02 has 41 references of `fmt`'s 24 004 to win and 1 802 of 88 286 in one repository
of application code ([known-limits.md](../../../../../analysis/known-limits.md)), slice 03 has 89
pairs of 3 300 in this repository.

## Slices, in order

| #   | Slice                                                                   | Depends on |
| --- | ----------------------------------------------------------------------- | ---------- |
| 01  | [Overloads of one arity by argument type](01-overloads-by-type.md)      | -          |
| 02  | [C++ `const` twins](02-cpp-const-twins.md)                              | -          |
| 03  | [C++ declarations behind an alias](03-cpp-declarations-behind-alias.md) | -          |
| 04  | [Type names taken for a class](04-type-names-taken-for-a-class.md)      | -          |

Slice 04 is about edges that are certain and wrong today. It is small, so it can go first.

## Done when

- Each slice: its tests red, then green; the edges on okhttp, gson, javapoet, Polly, Newtonsoft.Json,
  serilog, alamofire, fmt and leveldb before and after, with 40 of the new certain ones and 40 of the
  lost ones read by a fixed seed, and none of them wrong.
- `bin/qa scip`: `fmt` and `javapoet` no lower than `tests/corpus/scip/baseline.json`.
- `random_saves_test.cpp` has a project for every new column or mark (ADR 0034).
