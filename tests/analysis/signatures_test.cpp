// What says which of a base's methods one overrides (extract/signatures.hpp): its parameters
// as spelled, C++'s words around its name, and the trait a Rust `impl` is of.
#include "analysis/extract/type_hints.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
namespace m = extract::modifier;

struct Case {
    std::string method; // as written in its class
    std::string parameters;
};

/// Defs::parameters of the one method of `text` called `f` (`F` in C#).
std::string parameters(const std::string& language, const std::string& text) {
    const auto facts = test::extract(language, text);
    std::string out = "none";
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const auto name = facts.str(facts.defs.name[d]);
        if ((name == "f" || name == "F") && facts.defs.kind[d] == extract::DefKind::method) {
            EXPECT_EQ(out, "none") << text;
            out = facts.parameters_of(d);
        }
    }
    return out;
}

void expect(const std::string& language, const std::string& before, const std::string& after,
            const std::vector<Case>& cases) {
    for (const auto& [method, wanted] : cases) {
        EXPECT_EQ(parameters(language, before + method + after), wanted) << language << method;
    }
}

TEST(Signatures, JavaErasesTypeArguments) {
    expect("java", "class A { ", " }",
           {{"void f() {}", "()"},
            {"public void f(int a, final List<String> b) {}", "(int,List)"},
            {"void f(String... all) {}", "(String[])"},
            {"static void f(java.util.Map.Entry e, byte[] b) {}", "(java.util.Map.Entry,byte[])"},
            // Its `T` is another in every method.
            {"<T> void f(T a) {}", ""}});
}

TEST(Signatures, CSharpKeepsWhatAnArgumentIsPassedBy) {
    expect("csharp", "class A { ", " }",
           {{"public void F() {}", "()"},
            {"void F(int a, ref  string b, out Point c) {}", "(int,ref string,out Point)"},
            {"void F(List< int > a, string b = \"x\") {}", "(List<int>,string)"},
            {"void F(string a, params object[] rest) {}", "(string,object[])"}});
}

TEST(Signatures, KotlinAndSwift) {
    expect("kotlin", "class A {\n    ", "\n}\n",
           {{"fun f() {}", "()"},
            {"fun f(a: Int, b: List<String> ) {}", "(Int,List<String>)"},
            {"fun f(vararg all: String, last: Int) {}", "(vararg String,Int)"}});
    expect("swift", "class A {\n    ", "\n}\n",
           {{"func f() {}", "()"},
            {"func f(a: Int, to b: String, _ c: [Int]) {}", "(a:Int,to:String,_:[Int])"}});
}

/// Defs::parameters of every definition of `text` called `f`, one behind the other.
std::string typescript(const std::string& text) {
    const auto facts = test::extract("typescript", text);
    std::string out;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.name[d]) == "f") {
            out += (out.empty() ? "" : " ") + std::string(facts.parameters_of(d)) + ";";
        }
    }
    return out;
}

TEST(Signatures, TypeScriptSaysWhatAFunctionThatItTakesIsCalledWith) {
    const std::vector<Case> cases{
        {"function f(a: Deps, b: number, c?: Rule[]) {}", "(Deps,,Array<Rule>);"},
        {"function f(cb: (c: Ctx, n: number) => void) {}", "(()<Ctx,>);"},
        {"function f(cb: (this: Till, c: Ctx) => void) {}", "(()<Ctx>);"},
        {"const f = (cb: ((c: Ctx) => void) | undefined) => {};", "(()<Ctx>);"},
        {"function f(a: A | B | null, b: A | string, c: A | A) {}", "(|<A,B>,|<A,->,A);"},
        // What the call decides, or nobody can say, is not told; nor is a union with such a part.
        {"function f<T>(all: T[], cb: (x: T) => void) {}", ";"},
        {"function f<T extends Row>(one: T, cb: (x: T) => void) {}", "(Row,);"},
        {"function f(a: Row, cb: <T>(x: T, c: Ctx) => void) {}", "(Row,);"},
        {"function f(a: Row, b: A | any, c: A | M[\"x\"]) {}", "(Row,,);"},
        // One written in place says where it is, from the name on, and how long.
        {"function f(p: { a: Scene }) {}", "({}:+5:12);"},
        {"const f = (p: { a: Scene }) => {};", "({}:+8:12);"},
        {"function f(cb: (p: { a: Scene }, q: {}) => void) {}", "(()<{}:+10:12,>);"},
        {"function f(a: A | { b: B } | { c: C }) {}", "(|<A,->);"},
        // The body of several signatures is none that a call sees.
        {"function f(a: Row): void;\nfunction f(a: any) {}", "(Row); (:-);"},
        {"export function f(a: Row): void;\n// both\nexport function f(a: any) {}", "(Row); (:-);"},
        {"class A { f(a: Row): void; f(a: any) {} g(a: Row): void; }", "(Row); (:-);"},
    };
    for (const auto& [text, wanted] : cases) {
        EXPECT_EQ(typescript(text), wanted) << text;
    }
}

// What each of several signatures accepts, behind its parameters (extract/typescript_accepts.hpp):
// of the only one nothing is told, and of the function behind them.
TEST(Signatures, TypeScriptTellsWhatEachOfSeveralAccepts) {
    const auto accepts = [](const std::string& text) {
        const auto facts = test::extract("typescript", text);
        std::string out;
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            const auto said = facts.called_with(d);
            const auto at = said.find('#');
            out += at == std::string_view::npos ? "-;" : std::string(said.substr(at + 1)) + ";";
        }
        return out;
    };
    const std::vector<Case> cases{
        {"declare function f(a: string): void;", "-;"},
        {"declare function f(): void;\ndeclare function f(a: string, b?: number): void;", ";s,?n;"},
        {"function f(a: 'row' | 12 | true): void;\nfunction f(a) {}", "'row'|=|t;-;"},
        {"declare function f(a: 1n | 2n): void;\ndeclare function f(a: bigint | 2): void;",
         "i;i|=;"},
        {"declare function f(a: Row, b: any): void;\n// both\ndeclare function f(a: string[]): "
         "void;",
         ".,*;a;"},
        {"declare function f(cb: (a: Row) => void): void;\ndeclare function f(cb: () => Row): "
         "void;",
         "c1;c;"},
        {"declare function f(cb: (...a: any[]) => void): void;\ndeclare function f(a: null): void;",
         "c99;u;"},
        // A tuple says how many it is, another name for one does not.
        {"declare function f(cb: (...a: []) => void): void;\n"
         "declare function f(cb: (a: Row, ...b: readonly [n: number, s?: string]) => void): void;",
         "c0;c3;"},
        {"declare function f(cb: (...a: [Row, ...Row[]]) => void): void;\n"
         "declare function f(cb: (...a: Parameters<G>) => void): void;",
         "c99;c;"},
        {"declare function f(...a: string[]): void;\ndeclare function f(...a: [Row]): void;",
         "...s;...?;"},
        {"declare function f<T>(a: T): void;\ndeclare function f<T>(a: T, b: T): void;", "*;.,.;"},
        {"declare function f<T extends string>(a: T): void;\n"
         "declare function f<T extends U, U extends T>(a: T): void;",
         "s;.;"},
        {"class A { f(this: A, a: object): void; f(a: 'a b'): void; f(a) {} }", "-;o;'';-;"},
    };
    for (const auto& [text, wanted] : cases) {
        EXPECT_EQ(accepts(text), wanted) << text;
    }
}

// Who counts in how many ways a file writes a name does not count what each call passes.
TEST(Signatures, AHintIsReadWithoutWhatItsCallsPass) {
    const std::vector<Case> cases{
        {"Shop find;'row';t()", "Shop find()"},
        {"find;'a'|n", "find"},
        {"on;'data';c1(1) '(0)", "on(1) '(0)"},
        {"Row<find;'a'(),'await>", "Row<find(),'await>"},
        {"held:rows,size;Shop find;s()", "held:rows,size;Shop find()"},
        {"Shop find()", "Shop find()"},
        {"", ""},
    };
    for (const auto& [hint, wanted] : cases) {
        EXPECT_EQ(extract::unpassed(hint), wanted) << hint;
    }
}

// `(...args) => {}` crashed the extraction: the type of a rest parameter was read, and it has none.
TEST(Signatures, TypeScriptTakesARestParameterWithoutAType) {
    const std::vector<Case> cases{
        {"const f: G = (...args) => {};", "(:G);"},
        {"class A { f: G = (...args) => {}; }", "(:G);"},
        {"class A { f(...args) {} }", ";"},
        {"function f(a: Row, ...args) {}", "(Row,...);"},
        {"function f(a: Row, cb: (...args) => void) {}", "(Row,);"},
    };
    for (const auto& [text, wanted] : cases) {
        EXPECT_EQ(typescript(text), wanted) << text;
    }
}

TEST(Signatures, TypeScriptTakesATupleForSoManyParameters) {
    const std::vector<Case> cases{
        {"function f(...args: [Auth, /* or */ Handler]) {}", "(Auth,Handler);"},
        {"function f(...args: [Auth, ...Handler[]]) {}", "(Auth,...Array<Handler>);"},
        {"function f(a: Row, ...args: [b: Auth, ...all: Handler[]]) {}",
         "(Row,Auth,...Array<Handler>);"},
        {"function f(...args: [Auth, ...Handlers]) {}", "(Auth,...Handlers);"},
        {"function f(...args: [Auth, ...string[]]) {}", "(Auth,...);"},
        // Which place the last has, the call says.
        {"function f(...args: [...Handler[], Auth]) {}", "(...Array<|<Handler,Auth>>);"},
        {"function f(...args: [...[Auth, Handler], Row]) {}", "(Auth,Handler,Row);"},
        {"function f(...args: [Row, ...all: [b: Auth, ...Handler[]]]) {}",
         "(Row,Auth,...Array<Handler>);"},
        {"function f(...args: [...[...Handler[]], Auth]) {}", "(...Array<|<Handler,Auth>>);"},
        {"function f(...args: [Auth, ...Handler[], Handler]) {}", "(Auth,...Array<Handler>);"},
        {"function f(...args: [Auth, ...Handlers, Handler]) {}", "(Auth,...);"},
        {"interface f { (h: A): void; (...h: [B, ...A[]]): void }", "(|<A,B>,...Array<A>);"},
    };
    for (const auto& [text, wanted] : cases) {
        EXPECT_EQ(typescript(text), wanted) << text;
    }
}

TEST(Signatures, TypeScriptSaysHowAValueOfATypeIsCalled) {
    const std::vector<Case> cases{
        {"type f = (c: Ctx, next: Next) => void;", "(Ctx,Next);"},
        {"type f<E, P extends string> = G<E, P> | M | undefined;", "(:|<G<=>,M>);"},
        {"type f<E> = G<E>;", "(:G<=>);"},
        {"type f = G;", ";"}, // its base says so
        {"type f = { a: A };", "(:-);"},
        {"type f = A & B;", ";"},
        {"interface f { a: A }", ";"},
        {"interface f<T> { (listener: (e: T) => void, all?: any[]): void }", "(()<=>,);"},
        // In each place what any of the signatures takes.
        {"interface f<E> { (h: H<E>): void; (path: string, ...h: H<E>[]): void }",
         "(|<H<=>,->,...Array<H<=>>);"},
        {"interface f { (h: A): void; (...h: [A, A]): void }", "(A,A);"},
        {"interface f { (h: A): void; (h: any): void }", ";"},
        {"class A { f?: (c: Ctx) => void; }", "(Ctx);"},
        {"class A { f: G = (c) => {}; }", "(:G);"},
        {"class A { f: G; }", ";"}, // its Defs::type says so
        {"interface A { f?: G | ((c: Ctx) => void) }", "(:|<G,()<Ctx>>);"},
    };
    for (const auto& [text, wanted] : cases) {
        EXPECT_EQ(typescript(text), wanted) << text;
    }
}

TEST(Signatures, GoKeepsTheResults) {
    expect("go", "package p\n\ntype T struct{}\n\n", "\n",
           {{"func (t T) f() {}", "()()"},
            {"func (t *T) f(a, b int, c ...string) error { return nil }",
             "(int,int,...string)(error)"},
            {"func (t T) f(chan int, map[string] bool) (n int, err error) { return }",
             "(chan int,map[string]bool)(int,error)"}});
    EXPECT_EQ(parameters("go", "package p\n\ntype I interface {\n\tf(x int) (string, error)\n}\n"),
              "(int)(string,error)");
}

TEST(Signatures, RustSaysHowAValueIsTaken) {
    expect("rust", "struct T;\nimpl T {\n    ", "\n}\n",
           {{"fn f() {}", "()"},
            {"fn f(n: u32) {}", "()"},
            {"fn f(self) {}", "(self)"},
            {"fn f(mut self, n: u32) {}", "(self)"},
            {"fn f(&self) {}", "(&self)"},
            {"fn f(&'a self) {}", "(&self)"},
            {"fn f(&mut self) {}", "(&mut self)"},
            {"fn f(self: Box<Self>) {}", ""}});
}

// Only a method that every value of the type has is told: another may have a trait's.
TEST(Signatures, RustSaysNothingOfAnImplForSomeValues) {
    const auto of = [](const std::string& impl) {
        return parameters("rust", "struct S<T>(T);\n" + impl + " {\n    fn f(&self) {}\n}\n");
    };
    EXPECT_EQ(of("impl<T> S<T>"), "(&self)");
    EXPECT_EQ(of("impl S<u8>"), "");
    EXPECT_EQ(of("impl<T: Copy> S<T>"), "");
    EXPECT_EQ(of("impl<T> S<T> where T: Copy"), "");
    EXPECT_EQ(of("impl<T: Copy> Load for S<T>"), "(&self)"); // a trait's says how it is taken
}

TEST(Signatures, ARustItemNamesTheTraitItsImplIsOf) {
    const auto on = [](const std::string& impl) {
        const auto facts =
            test::extract("rust", "struct S;\n" + impl + " {\n    fn f(&self) {}\n}\n");
        const auto at = test::find_def(facts, "S::f");
        return at == extract::kNone ? "no S::f" : std::string(facts.receiver_of(at));
    };
    EXPECT_EQ(on("impl Load for S"), "Load");
    EXPECT_EQ(on("impl crate::io::Load<u8> for S"), "crate::io::Load");
    EXPECT_EQ(on("impl S"), "");
}

TEST(Signatures, CppReadsTheWordsAroundTheName) {
    const auto facts = test::extract("cpp", "struct B {\n"
                                            "    virtual ~B() = default;\n"
                                            "    virtual int plain(int);\n"
                                            "    virtual int& ref() { static int n; return n; }\n"
                                            "    int not_virtual() const;\n"
                                            "};\n"
                                            "struct D : B {\n"
                                            "    int plain(int) override;\n"
                                            "    int& ref() final { static int n; return n; }\n"
                                            "    virtual void last() final;\n"
                                            "};\n");
    const auto of = [&](const std::string& name) {
        const auto at = test::find_def(facts, name);
        EXPECT_NE(at, extract::kNone) << name;
        return at == extract::kNone ? 0U : unsigned{facts.defs.modifiers[at]};
    };
    EXPECT_EQ(of("B::plain"), unsigned{m::virtual_});
    EXPECT_EQ(of("B::ref"), unsigned{m::virtual_});
    EXPECT_EQ(of("B::not_virtual"), 0U);
    EXPECT_EQ(of("D::plain"), unsigned{m::override_});
    EXPECT_EQ(of("D::ref"), unsigned{m::override_} | unsigned{m::final_});
    EXPECT_EQ(of("D::last"), unsigned{m::virtual_} | unsigned{m::final_});
}

TEST(Signatures, JavaSaysOverrideInAnAnnotation) {
    const auto facts = test::extract("java", "class A { @Override public String toString() "
                                             "{ return \"Override\"; } void own() {} }");
    EXPECT_EQ(facts.defs.modifiers[test::find_def(facts, "A.toString")], m::override_);
    EXPECT_EQ(facts.defs.modifiers[test::find_def(facts, "A.own")], 0U);
}

} // namespace
