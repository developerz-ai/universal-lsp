# 04 — Type names taken for a class

> Part of [overview.md](overview.md). Owner agent: `analysis-dev`. Area: `analysis/src/resolve/inherited_types.cpp`,
> `analysis/src/types/`, `analysis/src/extract/`.

## Why

Both are certain and wrong in 1.4.0, where the repository has a class of the name. Both are pinned in
`tests/analysis/resolve_written_types_test.cpp` and listed in `known-limits.md`.

## Work

1. **Swift: an extension does not know the type parameters of its type.** In `extension Box { func
   run(s: T) }` of `struct Box<T>`, `T` is taken for a class `T`. `Element`, `Key` and `Value` are the
   names to fear. The parameters of a type have to be a fact of its definition, for Box may stand in
   another file, and a save of that file has to reach the extension.
2. **Java, Kotlin: what an object without a class takes from its base.** In the body of `new Base() { }`
   and `object : Base() { }`, `Kit` is `Base.Kit`. The facts have no definition for that body, so the
   names in it cannot be told from the others of the function. Either it gets a span in the facts, or
   a name that a base of an object in the function also has is a guess in all of the function. The
   second one costs certain edges: measure it on okhttp (`object : Interceptor`).

## Done when

The two pins say what is right and lose their `Pinned`, and the edges lost on alamofire and okhttp are
read.
