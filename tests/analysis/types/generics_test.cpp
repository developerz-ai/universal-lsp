// Generics and interfaces: a type parameter is a variable instantiated per
// use, a bounded one stays unknown; an interface or an object type alias is
// a nominal type with members, like a class.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

TEST(TypesGenerics, AGenericFunctionIsInstantiatedPerCall) {
    const std::string text = "class Store {}\n"
                             "function first<T>(xs: T[]): T { return xs[0]; }\n"
                             "const got = first([new Store()]);\n"
                             "const n = first([1, 2]);\n"
                             "const s = first(['a']);\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "got"), "Store");
    EXPECT_EQ(test::type_at(in, text, "n ="), "number");
    EXPECT_EQ(test::type_at(in, text, "s ="), "string");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesGenerics, ATypeParameterNeverReadsAClassOfTheSameName) {
    const std::string text = "function first<T>(xs: T[]): T { return xs[0]; }\n"
                             "const got = first([new Date()]);\n"
                             "class T {}\n";
    const auto in = test::infer_text("typescript", text);
    // `Date` is a nominal the file does not declare; `T` the class is not it.
    EXPECT_EQ(test::type_at(in, text, "got"), "Date");
}

TEST(TypesGenerics, ABoundedTypeParameterIsUnknown) {
    const std::string text = "class Base { size(): number { return 1; } }\n"
                             "function keep<T extends Base>(x: T): T { return x; }\n"
                             "const k = keep(new Base());\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "k ="), "<none>");
}

TEST(TypesGenerics, AGenericArrowIsInstantiatedPerCall) {
    const std::string text = "const wrap = <T>(x: T): T[] => [x];\n"
                             "const a = wrap(1);\n"
                             "const b = wrap('b');\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "a ="), "number[]");
    EXPECT_EQ(test::type_at(in, text, "b ="), "string[]");
}

TEST(TypesGenerics, AGenericClassSubstitutesItsArguments) {
    const std::string text = "class Store { save(): void {} }\n"
                             "class Box<T> {\n"
                             "  value: T;\n"
                             "  get(): T { return this.value; }\n"
                             "}\n"
                             "const box: Box<Store> = new Box<Store>();\n"
                             "const inside = box.get();\n"
                             "const field = box.value;\n"
                             "const made = new Box<number>().get();\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "inside"), "Store");
    EXPECT_EQ(test::type_at(in, text, "field"), "Store");
    EXPECT_EQ(test::type_at(in, text, "made"), "number");
    EXPECT_EQ(test::type_at(in, text, "box:"), "Box<Store>");
}

TEST(TypesGenerics, AGenericMethodIsInstantiatedPerCall) {
    const std::string text = "class Box<T> {\n"
                             "  value: T;\n"
                             "  id<U>(u: U): U { return u; }\n"
                             "  keep<U>(u: U): T { return this.value; }\n"
                             "}\n"
                             "const words = new Box<string>();\n"
                             "const nums = new Box<number>();\n"
                             "const first = words.id(1);\n"
                             "const second = words.id('s');\n"
                             "const word = words.keep(1);\n"
                             "const num = nums.keep('s');\n"
                             "const detached = words.id;\n"
                             "const third = detached(2);\n"
                             "const fourth = detached('t');\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "first ="), "number");
    EXPECT_EQ(test::type_at(in, text, "second ="), "string");
    EXPECT_EQ(test::type_at(in, text, "word ="), "string");
    EXPECT_EQ(test::type_at(in, text, "num ="), "number");
    EXPECT_EQ(test::type_at(in, text, "third ="), "number");
    EXPECT_EQ(test::type_at(in, text, "fourth ="), "string");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesGenerics, ARawGenericClassReadsUnknownMembers) {
    const std::string text = "class Box<T> { value: T; }\n"
                             "const raw = new Box();\n"
                             "const v = raw.value;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "v ="), "<none>");
}

TEST(TypesGenerics, TwoUsesOfAGenericClassStayApart) {
    const std::string text = "class Box<T> { value: T; }\n"
                             "const a: Box<number> = new Box<number>();\n"
                             "const b: Box<string> = new Box<string>();\n"
                             "const x = a.value;\n"
                             "const y = b.value;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "x ="), "number");
    EXPECT_EQ(test::type_at(in, text, "y ="), "string");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesGenerics, AWriteThroughOneUseNeverTypesAnother) {
    const std::string text = "class Box<T> { value: T; }\n"
                             "const a: Box<string> = new Box<string>();\n"
                             "a.value = 's';\n"
                             "const b: Box<number> = new Box<number>();\n"
                             "const y = b.value;\n"
                             "const raw = new Box();\n"
                             "const z = raw.value;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "y ="), "number");
    EXPECT_EQ(test::type_at(in, text, "z ="), "<none>");
}

TEST(TypesInterfaces, AnInterfaceTypesItsMembers) {
    const std::string text = "class Store {}\n"
                             "interface Shape {\n"
                             "  area(): number;\n"
                             "  owner: Store;\n"
                             "}\n"
                             "function measure(s: Shape) {\n"
                             "  const a = s.area();\n"
                             "  const o = s.owner;\n"
                             "}\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "a ="), "number");
    EXPECT_EQ(test::type_at(in, text, "o ="), "Store");
}

TEST(TypesInterfaces, ClassHeritageUsesValuesAndInterfaceHeritageUsesTypes) {
    const std::string text = "interface Wrong { get(): string }\n"
                             "class Right { get(): number { return 1; } }\n"
                             "type Base = Wrong;\n"
                             "const Base = Right;\n"
                             "class Child extends Base {}\n"
                             "interface Shape extends Base {}\n"
                             "const valueResult = new Child().get();\n"
                             "function read(value: Shape) { const typeResult = value.get(); }\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "valueResult ="), "number");
    EXPECT_EQ(test::type_at(in, text, "typeResult ="), "string");
}

TEST(TypesInterfaces, AnInterfaceInheritsThroughExtends) {
    const std::string text = "interface Named { name(): string; }\n"
                             "interface Sized { size(): number; }\n"
                             "interface Item extends Named, Sized {}\n"
                             "declare const item: Item;\n"
                             "const n = item.name();\n"
                             "const z = item.size();\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "n ="), "string");
    EXPECT_EQ(test::type_at(in, text, "z ="), "number");
}

TEST(TypesInterfaces, AGenericInterfaceSubstitutesItsArguments) {
    const std::string text = "interface Holder<T> { held(): T; }\n"
                             "function open(h: Holder<boolean>) {\n"
                             "  const v = h.held();\n"
                             "}\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "v ="), "boolean");
}

TEST(TypesInterfaces, AGenericBaseKeepsItsArguments) {
    const std::string text = "interface Holder<T> { held(): T; }\n"
                             "interface Child extends Holder<boolean> {}\n"
                             "class Box<U> { value: U; }\n"
                             "class Shelf<V> extends Box<V[]> {}\n"
                             "function open(c: Child, s: Shelf<number>) {\n"
                             "  const v = c.held();\n"
                             "  const w = s.value;\n"
                             "}\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "v ="), "boolean");
    EXPECT_EQ(test::type_at(in, text, "w ="), "number[]");
}

TEST(TypesInterfaces, AnAliasMayNameOneDeclaredLater) {
    const std::string text = "type A = B;\n"
                             "type B = number;\n"
                             "type Loop = Loop;\n"
                             "const x: A = 1;\n"
                             "const y: Loop = 1;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "x:"), "number");
    EXPECT_EQ(test::type_at(in, text, "y:"), "<none>");
}

TEST(TypesInterfaces, AliasExpansionHasABoundedDepth) {
    std::string text;
    for (int i = 0; i < 260; ++i) {
        text += "type Alias" + std::to_string(i) + " = Alias" + std::to_string(i + 1) + ";\n";
    }
    text += "type Alias260 = number;\nconst deep: Alias0 = 1;\nconst near: Alias120 = 1;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "deep:"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "near:"), "number");
}

TEST(TypesInterfaces, AliasExpansionIsCappedInHopsNotInStack) {
    // The cap counts the aliases not read yet that one name leads through
    // (kMaxAliasHops = 200), so the answer at the edge is the same whatever a
    // stack frame weighs on this compiler: 200 read, 201 do not. An alias
    // already read is one hop, so what was asked before does change the
    // answer: Alias60 is unknown at `over`, and `number` at `again`, once
    // `edge` has read Alias61.
    std::string text;
    for (int i = 0; i < 260; ++i) {
        text += "type Alias" + std::to_string(i) + " = Alias" + std::to_string(i + 1) + ";\n";
    }
    text += "type Alias260 = number;\n"
            "const over: Alias60 = 1;\n"
            "const edge: Alias61 = 1;\n"
            "const again: Alias60 = 1;\n"
            "const wrapped: Array<Alias100> = [];\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "over:"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "edge:"), "number");
    EXPECT_EQ(test::type_at(in, text, "again:"), "number");
    EXPECT_EQ(test::type_at(in, text, "wrapped:"), "number[]");
}

TEST(TypesInterfaces, ACyclicAliasIsReadOnceAndKeptUnknown) {
    // Each use of a cyclic alias is one lookup, not a walk to the hop cap: 600
    // uses fit a budget that 600 walks of 200 hops (120,000 steps) would not,
    // so the binding after them is still typed.
    std::string text = "type Loop = Loop;\ntype A = B;\ntype B = C;\ntype C = A;\n";
    for (int i = 0; i < 300; ++i) {
        text += "const l" + std::to_string(i) + ": Loop = 1;\n";
        text += "const c" + std::to_string(i) + ": B = 1;\n";
    }
    text += "const last = 1;\n";
    const auto in = test::infer_text("typescript", text, 40'000);
    EXPECT_EQ(test::type_at(in, text, "l0:"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "l299:"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "c0:"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "c299:"), "<none>");
    EXPECT_FALSE(in.types->exhausted());
    EXPECT_EQ(test::type_at(in, text, "last ="), "number");
}

TEST(TypesInterfaces, AnAliasChainSpendsTheFilesBudget) {
    // A hop is a step of the file's budget, never free work: the same file
    // needs at least a hundred steps more when its one annotation leads
    // through 150 aliases than when it names `number`.
    std::string aliases;
    for (int i = 0; i < 150; ++i) {
        aliases += "type Alias" + std::to_string(i) + " = Alias" + std::to_string(i + 1) + ";\n";
    }
    aliases += "type Alias150 = number;\n";
    const auto least = [](const std::string& text) {
        std::uint64_t low = 1;
        std::uint64_t high = 1'000'000;
        while (low < high) {
            const auto mid = low + ((high - low) / 2);
            if (test::infer_text("typescript", text, mid).types->exhausted()) {
                low = mid + 1;
            } else {
                high = mid;
            }
        }
        return low;
    };
    const auto chained = aliases + "const x: Alias0 = 1;\n";
    EXPECT_EQ(test::type_at(test::infer_text("typescript", chained), chained, "x:"), "number");
    EXPECT_GE(least(chained), least(aliases + "const x: number = 1;\n") + 100);
}

TEST(TypesInterfaces, AnAsyncFunctionAdoptsTheReturnedPromise) {
    const std::string text = "async function load() { return 1; }\n"
                             "async function forward() { return load(); }\n"
                             "const result = forward();\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "Promise<number>");
}

TEST(TypesInterfaces, AnAsyncFunctionUnwrapsNestedThenables) {
    const std::string text = "function nested(): Promise<Promise<number>> { throw 0; }\n"
                             "async function forward() { return nested(); }\n"
                             "const result = forward();\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "Promise<number>");
}

TEST(TypesInterfaces, AnAliasIsScopedLikeAName) {
    const std::string text = "type X = number;\n"
                             "function f() {\n"
                             "  type X = string;\n"
                             "  const inner: X = 's';\n"
                             "}\n"
                             "const outer: X = 1;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "inner"), "string");
    EXPECT_EQ(test::type_at(in, text, "outer"), "number");
}

TEST(TypesInterfaces, AnObjectTypeAliasIsNominalWithMembers) {
    const std::string text = "type Point = { x: number; label(): string };\n"
                             "function show(p: Point) {\n"
                             "  const x = p.x;\n"
                             "  const l = p.label();\n"
                             "}\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "x = p"), "number");
    EXPECT_EQ(test::type_at(in, text, "l ="), "string");
}

TEST(TypesInterfaces, AUnionAliasIsUnknownNotAClass) {
    const std::string text = "class A { a(): number { return 1; } }\n"
                             "class B { a(): number { return 2; } }\n"
                             "type AB = A | B;\n"
                             "function f(x: AB) {\n"
                             "  const r = x.a();\n"
                             "}\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "r ="), "<none>");
}

TEST(TypesInterfaces, AnInnerAliasShadowsAnOuterTypeParameter) {
    const std::string text = "function f<T>() { { type T = string; let result: T; } }";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result:"), "string");
}

TEST(TypesInterfaces, AnAsyncGeneratorReturnsItsDeclaredIterator) {
    const std::string text = "async function* values(): AsyncGenerator<number> { yield 1; }\n"
                             "const result = values();";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "AsyncGenerator<number>");
}

TEST(TypesInterfaces, HoverTextHasAFixedOutputBudget) {
    const std::string name(5000, 'x');
    const std::string text = "let result: " + name + ";";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result:"), "…");
}

TEST(TypesInterfaces, MergedInterfacesShareTheirTypeParameters) {
    const std::string text = "interface Box<T> { a: T; } interface Box<T> { b: T; }\n"
                             "declare const box: Box<number>; const result = box.b;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "number");
}

TEST(TypesInterfaces, ShadowedGenericInterfacesKeepSeparateMembers) {
    const std::string text = "interface Box<T> { get(): T; }\n"
                             "function f(box: Box<number>) {\n"
                             "  { const inner: Box<string> = null as any;\n"
                             "    interface Box<T> { get(): T[]; }\n"
                             "    const scopedResult = inner.get(); }\n"
                             "  const outerResult = box.get();\n"
                             "}\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "scopedResult"), "string[]");
    EXPECT_EQ(test::type_at(in, text, "outerResult"), "number");
}

TEST(TypesInterfaces, AShorterBasePathCanReachMoreAncestors) {
    std::string text = "interface Leaf { get(): number }\ninterface Shared extends Leaf {}\n";
    for (int i = 0; i < 7; ++i) {
        text += "interface A" + std::to_string(i) + " extends " +
                (i == 0 ? "Shared" : "A" + std::to_string(i - 1)) + " {}\n";
    }
    text += "interface Root extends A6, Shared {}\n"
            "declare const root: Root; const result = root.get();\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "number");
}

TEST(TypesInterfaces, AwaitPreservesUnionsInsideAndOutsidePromises) {
    const std::string text =
        "async function f(a: Promise<number | string>, b: Promise<number> | string) {\n"
        "  const inside = await a; const outside = await b;\n}\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "inside ="), "number | string");
    EXPECT_EQ(test::type_at(in, text, "outside ="), "number | string");
}

TEST(TypesInterfaces, AwaitDoesNotTreatStructuralThenablesAsPlainValues) {
    const std::string text =
        "interface Thenable { then(f: (n: number) => void): void }\n"
        "async function f(a: Thenable | Promise<number>) { const awaited = await a; }\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "awaited ="), "<none>");
}

TEST(TypesInterfaces, ExplicitArgumentsBindDefaultedTypeParameters) {
    const std::string text = "class Box<T = string> { value!: T }\n"
                             "const result = new Box<number>().value;\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "number");
}

TEST(TypesInterfaces, AnInheritedTypeAliasKeepsTheBaseArguments) {
    const std::string text = "interface Box<T> { get(): T }\n"
                             "type Base = Box<boolean>;\n"
                             "interface Child extends Base {}\n"
                             "declare const child: Child; const result = child.get();\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "boolean");
}

// Three parse as two in one: the first that has the member is meant, as in TypeScript.
TEST(TypesInterfaces, AnIntersectionsTypesAreAskedInTheirOrder) {
    const std::string text = "interface First { stop(): string }\n"
                             "interface Second { stop(): number }\n"
                             "interface Third { stop(): boolean }\n"
                             "type All = First & Second & Third;\n"
                             "declare const all: All; const result = all.stop();\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "result ="), "string");
}

TEST(TypesInterfaces, AnImportedOrInheritedThenableCannotBeRuledOutLocally) {
    const std::string text = "import { Task } from './task';\n"
                             "class Local extends Task {}\n"
                             "async function f(a: Task, b: Local) {\n"
                             "  const imported = await a; const inherited = await b;\n"
                             "}\n";
    const auto in = test::infer_text("typescript", text);
    EXPECT_EQ(test::type_at(in, text, "imported ="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "inherited ="), "<none>");
}

} // namespace
