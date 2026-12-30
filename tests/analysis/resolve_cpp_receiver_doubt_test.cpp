// C++ member calls whose receiver looks typed and is not proven: the edge to
// what it looks like must not be certain (resolve/cpp_receivers.cpp).
#include "cpp_targets.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Files;

/// The certain calls of member `m` in `files`, as `S::m`: an edge the name
/// alone or a declared type suggests is `heuristic`, and none of them.
std::string proven(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto all = test::reference_edges(g);
    const std::string mark = "-calls[resolved]-> ";
    std::string out;
    for (auto at = all.find(mark); at != std::string::npos; at = all.find(mark, at + 1)) {
        const auto line = all.substr(at + mark.size(), all.find('\n', at) - at - mark.size());
        if (line.ends_with("::m")) {
            out += (out.empty() ? "" : " ") + line.substr(line.find(':') + 1);
        }
    }
    return out;
}

const std::string kTypes = "struct S { void m(); }; struct T { void m(); };\n";

std::string in(const std::string& code) {
    return proven({{"a.cpp", kTypes + code + "\n"}});
}

// --- a value called as a class ---

TEST(CppReceiverDoubt, AValueIsNotTheClassItIsCalledAs) {
    EXPECT_EQ(in("void f() { auto S = unknown(); S.m(); }"), "");
    EXPECT_EQ(in("void f() { auto [S, n] = unknown(); S.m(); }"), "");
    EXPECT_EQ(in("void f() { for (auto& S : unknown()) { S.m(); } }"), "");
    EXPECT_EQ(in("void f() { auto l = [](auto& S) { S.m(); }; }"), "");
    EXPECT_EQ(in("struct Desk { lib::mutex S; void f() { S.m(); this->S.m(); } };"), "");
    EXPECT_EQ(in("struct Desk : lib::base { void f() { S.m(); } };"), "");
    EXPECT_EQ(in("void f() { x.S.m(); }"), "");
    EXPECT_EQ(in("struct { void m(); } box; void f() { x.box.m(); }"), "");
    // What the class inherits is no more proven.
    EXPECT_EQ(in("struct U : S {}; void f() { auto U = unknown(); U.m(); }"), "");
}

TEST(CppReceiverDoubt, AValueWhoseTypeIsKnownIsOfThat) {
    EXPECT_EQ(in("void f(T& S) { S.m(); }"), "T::m");
    EXPECT_EQ(in("void f() { S S; S.m(); }"), "S::m");
    EXPECT_EQ(in("struct { void m(); } box; void f() { box.m(); }"), "box::m");
}

// --- where a name is looked up ---

TEST(CppReceiverDoubt, AVariablesTypeIsLookedUpWhereItIsDeclared) {
    EXPECT_EQ(in("void f() { S s; { struct S { void m(); }; s.m(); } }"), "S::m");
    EXPECT_EQ(in("void f() { S s; { using S = T; s.m(); } }"), "S::m");
    EXPECT_EQ(in("void f(S s) { struct S { void m(); }; s.m(); }"), "S::m");
    EXPECT_EQ(in("void f() { S s; { struct S { void m(); }; auto& r = s; r.m(); } }"), "S::m");
    EXPECT_EQ(in("void f() { static S s; struct L { struct S { void m(); };\n"
                 "void g() { s.m(); } }; }"),
              "S::m");
    EXPECT_EQ(in("namespace b { struct S { void m(); }; }\n"
                 "void f() { S s; { using b::S; s.m(); } }"),
              "S::m");
    EXPECT_EQ(in("S make(); void f() { auto s = make(); { T make(); s.m(); } }"), "S::m");
}

TEST(CppReceiverDoubt, AnInitializerIsReadBeforeItsOwnName) {
    EXPECT_EQ(in("void f(S& s, T& t) { auto l = [s = t] { s.m(); }; }"), "T::m");
    EXPECT_EQ(in("void f(S s) { auto l = [s = std::move(s)] { s.m(); }; }"), "S::m");
    EXPECT_EQ(in("void f(S& s) { auto l = [s = unknown()] { s.m(); }; }"), "");
    EXPECT_EQ(in("void f(S& s, T& t) { auto l = [s = t, u = s] { u.m(); }; }"), "S::m");
    EXPECT_EQ(in("struct All { std::vector<S> items; };\n"
                 "void f(All& s) { for (auto& s : s.items) s.m(); }"),
              "S::m");
}

// `S s(x);` reads as a function that takes an `x`; a member is called on no function.
TEST(CppReceiverDoubt, AVariableThatReadsAsAFunctionHidesTheOneOutside) {
    EXPECT_EQ(in("void f(T& s, int x) { { S s(x); s.m(); } }"), "S::m");
}

TEST(CppReceiverDoubt, APathIsNotReadThroughANameThatHidesItsHead) {
    const std::string inner = "struct A { struct I { void m(); }; static S make(); };\n";
    EXPECT_EQ(in(inner + "void f() { A::I x; x.m(); }"), "A::I::m");
    EXPECT_EQ(in(inner + "struct B { struct I { void m(); }; };\n"
                         "void f() { using A = B; A::I x; x.m(); }"),
              "B::I::m");
    EXPECT_EQ(in(inner + "template <class A> void f() { auto x = A::make(); x.m(); }"), "");
    const std::string held = "struct H { using P = S*; };\n";
    EXPECT_EQ(in(held + "void f(H::P p) { p->m(); }"), "S::m");
    EXPECT_EQ(in(held + "template <class H> void f(typename H::P p) { p->m(); }"), "");
    EXPECT_EQ(in(held + "struct G {}; void f() { using H = G; H::P p; p->m(); }"), "");
    EXPECT_EQ(in(inner + "template <class A> struct W { typename A::I x; void f() { x.m(); } };"),
              "");
    EXPECT_EQ(in(inner + "template <class A> void f(std::vector<typename A::I> v) { v[0].m(); }"),
              "");
}

// Not a receiver, and the same question: whose `g` is `A::g`?
TEST(CppReceiverDoubt, ACallThroughAHiddenHeadIsNotCertain) {
    const std::string lib = "struct A { static void g(); }; struct B { static void g(); };\n";
    const std::string sure = "calls[resolved]-> a.cpp:A::g";
    const auto edges = [&](const std::string& code) {
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"a.cpp", lib + code + "\n"}});
        return test::reference_edges(g);
    };
    EXPECT_NE(edges("void f() { A::g(); }").find(sure), std::string::npos);
    EXPECT_NE(edges("void f(int A) { A::g(); }").find(sure), std::string::npos);
    EXPECT_EQ(edges("template <class A> void f() { A::g(); }").find(sure), std::string::npos);
    EXPECT_EQ(edges("void f() { using A = B; A::g(); }").find(sure), std::string::npos);
}

// Its return type stands in front of the name that opens the owner's scope.
TEST(CppReceiverDoubt, AReturnTypeOutsideTheClassIsLookedUpThere) {
    EXPECT_EQ(proven({{"a.hpp", "#pragma once\nstruct S { void m(); };\n"
                                "namespace n { struct S { void m(); }; ::S make(); }\n"},
                      {"a.cpp", "#include \"a.hpp\"\nS n::make() { return {}; }\n"
                                "void f() { n::make().m(); }\n"}}),
              "S::m");
    EXPECT_EQ(in("struct W { struct S { void m(); }; auto p() -> S; };\n"
                 "auto W::p() -> S { return {}; }\nvoid f(W w) { w.p().m(); }"),
              "W::S::m");
}

TEST(CppReceiverDoubt, AFunctionTemplateInAClassTemplateIsNoConstruction) {
    EXPECT_EQ(in("template <class X> struct A { template <class U> static U f(); void m(); };\n"
                 "void g() { A<int>::f<S>().m(); }"),
              "");
}

// --- specializations ---

TEST(CppReceiverDoubt, ASpecializationMayBeTheOneMeant) {
    const std::string kept =
        "template <class X> struct Kept { Kept(X); void m(); static S make();\n"
        "struct In { void m(); }; };\n";
    const std::string written = "template <> struct Kept<int> { Kept(int); void m();\n"
                                "static T make(); struct In { void m(); }; };\n";
    const std::string both = kept + written;
    for (const std::string use :
         {"void f() { Kept<int>(1).m(); }", "void f() { Kept<int>{1}.m(); }",
          "void f() { auto k = Kept<int>(1); k.m(); }", "void f() { Kept(1).m(); }",
          "void f() { Kept k{1}; k.m(); }", "void f(Kept<int>::In i) { i.m(); }",
          "void f() { Kept<int>::make().m(); }", "struct D : Kept<int> {}; void f(D d) { d.m(); }",
          "struct D : Kept<int> { void g() { this->m(); } };"}) {
        EXPECT_NE(in(kept + use), "") << use;
        EXPECT_EQ(in(both + use), "") << use;
    }
    // In the template itself, `this` is of the template.
    EXPECT_EQ(in("template <class X> struct K { void m(); void g() { this->m(); } };\n"
                 "template <> struct K<int> { void m(); };"),
              "K::m");
}

TEST(CppReceiverDoubt, AMemberWrittenOutForOneArgumentIsAnother) {
    const std::string kept = "template <class X> struct Kept { void m(); };\n";
    const std::string use = "void f(Kept<int> k) { k.m(); }";
    EXPECT_EQ(in(kept + "template <> void Kept<int>::m() {}\n" + use), "");
    EXPECT_EQ(in(kept + "template <class X> void Kept<X>::m() {}\n" + use), "Kept::m");
}

// --- `#if` ---

TEST(CppReceiverDoubt, AFieldAnIfHoldsMayNotHideTheBasesOne) {
    const std::string cls = "struct B { S f; }; struct D : B {\n#if FLAG\nT f;\n#endif\n";
    EXPECT_EQ(in(cls + "void g() { f.m(); } };"), "");
    EXPECT_EQ(in(cls + "void g(); };\n#if FLAG\nvoid D::g() { f.m(); }\n#endif"), "T::m");
    EXPECT_EQ(in("struct D {\n#if FLAG\nT f;\nvoid g() { f.m(); }\n#else\nS f;\n"
                 "void h() { f.m(); }\n#endif\n};"),
              "T::m S::m");
}

TEST(CppReceiverDoubt, AMemberAnIfHoldsMayNotHideTheBasesOne) {
    const auto cls = [](const std::string& base, const std::string& own) {
        return "struct B { " + base + " }; struct D : B {\n#if FLAG\n" + own + "\n#endif\n};\n";
    };
    EXPECT_EQ(in(cls("void m();", "void m();") + "void f(D d) { d.m(); }"), "");
    EXPECT_EQ(in(cls("S g();", "T g();") + "void f(D d) { d.g().m(); }"), "");
    // Its body may be in an `#if`: the member is there either way.
    EXPECT_EQ(in("struct C { void m(); };\n#if FLAG\nvoid C::m() {}\n#endif\n"
                 "void f(C c) { c.m(); }"),
              "C::m");
}

TEST(CppReceiverDoubt, AnAliasAnIfHoldsMayBeAnother) {
    EXPECT_EQ(in("#if FLAG\nusing P = S*;\n#endif\nvoid f(P p) { p->m(); }"), "");
    EXPECT_EQ(in("#if FLAG\nusing P = S*;\nvoid f(P p) { p->m(); }\n#endif"), "S::m");
}

// The outer `P` is a definition of another file, with a row this one has not:
// the sanitizer build sees a read past the alias's own table.
TEST(CppReceiverDoubt, AnAliasBesideAnotherFilesTypeIsNotReadByItsRow) {
    std::string many = "#pragma once\n";
    for (int i = 0; i < 64; ++i) {
        many += "struct Pad" + std::to_string(i) + " {};\n";
    }
    EXPECT_EQ(proven({{"outer.hpp", many + "struct P { void m(); };\n"},
                      {"a.cpp", "#include \"outer.hpp\"\nnamespace n {\nstruct S { void m(); };\n"
                                "#if FLAG\nusing P = S;\n#endif\nvoid f(P p) { p.m(); } }\n"}}),
              "");
}

// --- operators, and names of the standard library ---

TEST(CppReceiverDoubt, AnAddressIsAPointerOnlyWithoutAnOperatorForIt) {
    const std::string use = "void f(A& a) { (&a)->m(); }";
    const std::string kept = "void f(A& a) { auto* p = &a; p->m(); }";
    for (const auto& f : {use, kept}) {
        EXPECT_EQ(in("struct A { void m(); };\n" + f), "A::m");
        EXPECT_EQ(in("struct A { void m(); A operator&(A) const; };\n" + f), "A::m");
        EXPECT_EQ(in("struct A : std::exception { void m(); };\n" + f), "A::m");
        EXPECT_EQ(in("struct A { void m(); T* operator&(); };\n" + f), "");
        EXPECT_EQ(in("struct A { void m(); T* operator &() { return nullptr; } };\n" + f), "");
        EXPECT_EQ(in("struct A { void m(); friend T* operator&(A&); };\n" + f), "");
        EXPECT_EQ(in("struct A { void m(); T* operator&(void); };\n" + f), "");
        EXPECT_EQ(in("struct A { void m(); template <class... X> T* operator&(X...); };\n" + f),
                  "");
        EXPECT_EQ(in("struct A { void m(); }; T* operator&(A&);\n" + f), "");
        EXPECT_EQ(in("struct B { T* operator&(); }; struct A : B { void m(); };\n" + f), "");
        EXPECT_EQ(in("struct A : ext::Base { void m(); };\n" + f), "");
    }
    EXPECT_EQ(in("struct A { void m(); T* operator&(); }; void f(A* a) { (*&a)->m(); }"), "A::m");
}

// The library declares no `operator&` of its own; a program may for its types.
TEST(CppReceiverDoubt, AnAddressOfALibraryObjectIsAPointerOnlyWithoutAnOperatorForIt) {
    const std::string use = "void f(std::optional<S> o) { (&o)->value().m(); }";
    EXPECT_EQ(in(use), "S::m");
    EXPECT_EQ(in("T* operator&(std::optional<S>&);\n" + use), "");
}

// What the library's shortcut reads of a template must be all its arguments say.
TEST(CppReceiverDoubt, ADeleterMayNameAnotherPointer) {
    for (const std::string use : {"p->m(); }", "p.get()->m(); }", "(*p).m(); }"}) {
        EXPECT_EQ(in("void f(std::unique_ptr<S> p) { " + use), "S::m") << use;
        std::string held = "struct D { using pointer = T*; void operator()(T*); };\n";
        held += "void f(std::unique_ptr<S, D> p) { ";
        EXPECT_EQ(in(held + use), "") << use;
    }
}

// `std::forward<S>(v)` is an `S`, whatever `v` is.
TEST(CppReceiverDoubt, AnExplicitTemplateArgumentSaysWhatTheValueIs) {
    const std::string derived = "struct V : S { void m(); };\n";
    for (const std::string use :
         {"std::forward<S>(v).m(); }", "std::move<S&>(v).m(); }", "std::as_const<S>(v).m(); }"}) {
        EXPECT_EQ(in("struct V : S { void m(); };\nvoid f(V& v) { " + use), "S::m") << use;
    }
    EXPECT_EQ(in(derived + "void f(V& v) { std::forward<V&>(v).m(); }"), "V::m");
    EXPECT_EQ(in(derived + "void f(V& v) { std::move(v).m(); }"), "V::m");
    EXPECT_EQ(in(derived + "template <class X> void f(V& v) { std::forward<X>(v).m(); }"), "");
    EXPECT_EQ(in(derived + "void f(V& v) { std::forward<S, T>(v).m(); }"), "");
}

TEST(CppReceiverDoubt, OnlyTheGlobalStdIsTheStandardLibrary) {
    const std::string own = "namespace app { namespace std {\n"
                            "template <class X> struct vector { T& front(); };\n"
                            "template <class X> struct unique_ptr { T* get(); };\n"
                            "template <class X> T make_unique(); T move(S&); }\n";
    const std::string outside = own + "}\n";
    for (const std::string body :
         {"void f(std::vector<S> v) { v.front().m(); }",
          "void f(std::unique_ptr<S> p) { p.get()->m(); }", "void f(S s) { std::move(s).m(); }",
          "void f(S s) { auto o = std::move(s); o.m(); }"}) {
        const std::string closed = body + " }";
        EXPECT_EQ(in("namespace app { " + closed), "S::m") << body;
        EXPECT_EQ(in(own + closed).find("S::m"), std::string::npos) << body;
        // From outside `app`, `std` is the library's again.
        EXPECT_EQ(in(outside + body), "S::m") << body;
    }
    EXPECT_EQ(in(own + "void f() { std::make_unique<S>()->m(); } }"), "");
    EXPECT_EQ(in(own + "} void f() { auto p = std::make_unique<S>(); p->m(); }"), "S::m");
    // A specialization of one of its templates opens the same `std`.
    EXPECT_EQ(in("namespace std { template <> struct hash<S> {}; }\n"
                 "namespace app { void f(std::vector<S> v) { v.front().m(); } }"),
              "S::m");
    EXPECT_EQ(in("namespace lib { template <class X> struct vector { T& front(); }; }\n"
                 "namespace app { namespace std = lib;\n"
                 "void f(std::vector<S> v) { v.front().m(); } }"),
              "T::m");
}

// --- what a class has of one name ---

TEST(CppReceiverDoubt, AFieldHidesAMemberOfABase) {
    const std::string call = "struct Call { T operator()(); };\n";
    EXPECT_EQ(in(call + "struct B { void m(); }; struct D : B { Call m; };\n"
                        "void f(D d) { d.m(); }"),
              "D::m");
    EXPECT_EQ(in(call + "struct B { S g(); }; struct D : B { Call g; };\n"
                        "void f(D d) { d.g().m(); }"),
              "");
}

// A name two bases supply is the one that dominates, or none ([class.member.lookup]):
// which is not worked out, so neither is certain.
TEST(CppReceiverDoubt, ANameTwoBasesSupplyIsNotCertain) {
    for (const std::string order : {"B, C", "C, B"}) {
        const std::string cls = "struct A { S f; S g(); void m(); };\nstruct B : virtual A {};\n"
                                "struct C : virtual A { T f; T g(); void m(); };\n"
                                "struct D : " +
                                order + " { void h() { f.m(); } void k(); };\n";
        EXPECT_EQ(in(cls + "void r(D d) { d.f.m(); d.g().m(); }"), "") << order;
        EXPECT_EQ(in(cls + "void r(D d) { d.m(); }"), "") << order;
        EXPECT_EQ(in(cls + "void D::k() { m(); }"), "") << order;
        EXPECT_EQ(in(cls + "void D::k() { this->m(); }"), "") << order;
        EXPECT_EQ(in(cls + "void D::k() { g().m(); }"), "") << order;
    }
    // Both reach the one `A`: it is that member, by either path.
    const std::string shared = "struct A { S f; S g(); void m(); };\nstruct B : virtual A {};\n"
                               "struct C : virtual A {}; struct D : B, C {};\n";
    EXPECT_EQ(in(shared + "void r(D d) { d.f.m(); }"), "S::m");
    EXPECT_EQ(in(shared + "void r(D d) { d.g().m(); }"), "S::m");
    EXPECT_EQ(in(shared + "void r(D d) { d.m(); }"), "A::m");
    // A base out of sight may have it too.
    const std::string unseen = "struct A { S f; S g(); void m(); };\nstruct D : A, ext::B {};\n";
    EXPECT_EQ(in(unseen + "void r(D d) { d.f.m(); }"), "");
    EXPECT_EQ(in(unseen + "void r(D d) { d.g().m(); }"), "");
    EXPECT_EQ(in(unseen + "void r(D d) { d.m(); }"), "");
}

// A base far up may have the name too: what a shallower one has is not the answer.
TEST(CppReceiverDoubt, ABaseFarUpMayHaveTheName) {
    std::string chain = "struct A { S f; S g(); void m(); };\n"
                        "struct B : virtual A { T f; T g(); void m(); };\nstruct L5 : B {};\n";
    for (int i = 4; i >= 1; --i) {
        chain += "struct L" + std::to_string(i) + " : L" + std::to_string(i + 1) + " {};\n";
    }
    for (const std::string order : {"virtual A, L1", "L1, virtual A"}) {
        const std::string cls = chain + "struct D : " + order + " {};\n";
        EXPECT_EQ(in(cls + "void r(D d) { d.f.m(); }"), "") << order;
        EXPECT_EQ(in(cls + "void r(D d) { d.g().m(); }"), "") << order;
        EXPECT_EQ(in(cls + "void r(D d) { d.m(); }"), "") << order;
    }
    // Its own member hides every base's, however deep.
    EXPECT_EQ(in(chain + "struct D : L1 { void m(); };\nvoid r(D d) { d.m(); }"), "D::m");
}

TEST(CppReceiverDoubt, AUsingDeclarationPicksTheBase) {
    const std::string bases =
        "struct A { S f; S g(); void m(); }; struct B { T f; T g(); void m(); "
        "};\nstruct D : A, B { using B::f; using B::g; using B::m;\n";
    EXPECT_EQ(in(bases + "void r() { f.m(); } };"), "");
    EXPECT_EQ(in(bases + "}; void r(D d) { d.g().m(); }"), "");
    EXPECT_EQ(in(bases + "}; void r(D d) { d.m(); }"), "");
    EXPECT_EQ(in("struct A { void m(); }; struct D : A { using A::m; };\nvoid r(D d) { d.m(); }"),
              "A::m");
}

// --- a save ---

// What casts the doubt is in a header the caller's file only reads.
TEST(CppReceiverDoubt, ADoubtThatComesWithASaveReachesTheCaller) {
    struct Case {
        std::string before;
        std::string after;
        std::string body;
    };

    const std::string cls = "struct B { S f; void m(); }; struct D : B {\n";
    const std::string kept = "template <class X> struct Kept { void m(); };\n";
    for (const auto& [before, after, body] : std::vector<Case>{
             {cls + "#if A\n#endif\nT f;\n};", cls + "#if A\nT f;\n#endif\n};", "D d; d.f.m();"},
             {cls + "#if A\n#endif\nvoid m();\n};", cls + "#if A\nvoid m();\n#endif\n};",
              "D d; d.m();"},
             {cls + "};", cls + "T* operator&();\n};", "D d; (&d)->m();"},
             {cls + "};", cls + "};\nT* operator&(D&);", "D d; (&d)->m();"},
             {cls + "};", cls + "T m;\n};", "D d; d.m();"},
             {kept, kept + "template <> struct Kept<int> { void m(); };", "Kept<int> k; k.m();"},
             {kept, kept + "template <> void Kept<int>::m() {}", "Kept<int> k; k.m();"},
             {kept, kept + "namespace app { namespace std { struct x; } }",
              "std::vector<S> v; v[0].m();"}}) {
        SCOPED_TRACE(after);
        const std::string head = "#pragma once\n" + kTypes;
        Files files{{"a.hpp", head + before + "\n"},
                    {"b.cpp", "#include \"a.hpp\"\nnamespace app { void f() { " + body + " } }\n"}};
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        const auto edges = test::reference_edges(g);
        const auto call = edges.find("f -calls[resolved]");
        ASSERT_NE(call, std::string::npos);
        const auto was = edges.substr(call, edges.find('\n', call) - call);
        files["a.hpp"] = head + after + "\n";
        test::feed(g, "a.hpp", files["a.hpp"]);
        g.settle();
        EXPECT_EQ(test::reference_edges(g).find(was), std::string::npos)
            << test::reference_edges(g);
        graph::CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(fresh, files);
        EXPECT_EQ(test::reference_edges(g), test::reference_edges(fresh));
    }
}

// --- the work ---

/// `classes` classes that each have a field `value` and call it, one a file or
/// all in one.
std::uint64_t examined(int classes, bool one_file) {
    Files files{{"s.hpp", "#pragma once\nstruct S { void m(); };\n"}};
    for (int i = 0; i < classes; ++i) {
        const auto n = std::to_string(i);
        auto& text = files[one_file ? "all.cpp" : "c" + n + ".cpp"];
        text += (text.empty() ? "#include \"s.hpp\"\n" : "") + std::string("struct C") + n +
                " { S value; void go() { value.m(); (&value)->m(); } };\n";
    }
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    EXPECT_EQ(g.resolver().stats().typed_receivers, static_cast<std::uint64_t>(classes) * 2);
    return g.resolver().stats().candidates_examined;
}

TEST(CppReceiverDoubt, AFieldIsFoundInItsClassHoweverManyHaveOneCalledThat) {
    for (const bool one_file : {false, true}) {
        const auto few = examined(20, one_file);
        EXPECT_GT(few, 0U);
        EXPECT_LE(examined(200, one_file), few * 11) << one_file;
    }
}

/// `D` has `n` bases that share one virtual base, which has `n` bases; the
/// first of those has `overloads` more `m`s.
std::uint64_t shared(int n, int overloads = 0) {
    std::string code;
    std::string more;
    for (int i = 0; i < overloads; ++i) {
        code += "struct U" + std::to_string(i) + ";\n";
        more += " void m(U" + std::to_string(i) + "*);";
    }
    code += "struct A0 { S f; void m();" + more + " };\n";
    std::string as = "A0";
    std::string bs;
    for (int i = 1; i < n; ++i) {
        code += "struct A" + std::to_string(i) + " {};\n";
        as += ", A" + std::to_string(i);
    }
    code += "struct V : " + as + " {};\n";
    for (int i = 0; i < n; ++i) {
        code += "struct B" + std::to_string(i) + " : virtual V {};\n";
        bs += (i == 0 ? "B" : ", B") + std::to_string(i);
    }
    code += "struct D : " + bs + " {};\nvoid r(D d) { d.f.m(); d.m(); (&d)->m(); }\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.cpp", kTypes + code}});
    EXPECT_NE(test::reference_edges(g).find("r -calls[resolved]-> a.cpp:A0::m"), std::string::npos);
    EXPECT_NE(test::reference_edges(g).find("r -calls[resolved]-> a.cpp:S::m"), std::string::npos);
    return g.resolver().stats().candidates_examined;
}

// A base every branch reaches is asked once a lookup, not once a branch.
TEST(CppReceiverDoubt, ASharedBaseIsAskedOnce) {
    const auto few = shared(10);
    EXPECT_GT(few, 0U);
    EXPECT_LT(shared(80), few * 12);
}

// What the shared base supplies is the same answer on every branch: not
// compared again on each.
TEST(CppReceiverDoubt, WhatASharedBaseSuppliesIsComparedOnce) {
    constexpr int branches = 80;
    constexpr int overloads = 80;
    const auto plain = shared(branches);
    EXPECT_LT(shared(branches, overloads), plain + 20 * overloads);
}

/// `D` reaches the virtual base `A` by `n` routes, every other one through
/// `V`, so `A` is asked at two depths; `A` has `overloads` more `m`s.
std::uint64_t alternating(int n, int overloads) {
    std::string code;
    std::string more;
    for (int i = 0; i < overloads; ++i) {
        code += "struct U" + std::to_string(i) + ";\n";
        more += " void m(U" + std::to_string(i) + "*);";
    }
    code += "struct A { void m();" + more + " };\nstruct V : virtual A {};\n";
    std::string xs;
    for (int i = 0; i < n; ++i) {
        code += "struct X" + std::to_string(i) + (i % 2 == 0 ? " : virtual A {};\n" : " : V {};\n");
        xs += (i == 0 ? "X" : ", X") + std::to_string(i);
    }
    code += "struct D : " + xs + " {};\nvoid r(D d) { d.m(); }\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.cpp", kTypes + code}});
    EXPECT_NE(test::reference_edges(g).find("r -calls[resolved]-> a.cpp:A::m"), std::string::npos);
    return g.resolver().stats().candidates_examined;
}

// One class's own members are one answer however deep it is asked from.
TEST(CppReceiverDoubt, WhatABaseSuppliesAtTwoDepthsIsComparedOnce) {
    constexpr int routes = 80;
    constexpr int overloads = 80;
    EXPECT_LT(alternating(routes, overloads), alternating(routes, 0) + 20 * overloads);
}

} // namespace
