// C++ member calls through what the source says of the receiver's type
// (resolve/cpp_receivers.cpp).
#include "cpp_targets.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

// `Other` has every member too: a name alone never decides.
const std::string kHeader = R"(#pragma once
#include <memory>
#include <vector>
namespace lib {
struct Part { void pm() const; };
struct S {
    void m() const;
    Part part() const;
    static S make();
    Part field;
    Part* ptr;
    auto later() const -> Part;
};
struct Other { void m() const; void pm() const; Other part(); Other field; Other* ptr; };
S build();
template <class T> struct Box { T* operator->(); T get(); T held; };
template <class T> struct Kept { void m(); };
template <> struct Kept<int> { void m(); };
}
)";

std::string edges(const std::string& code) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"s.hpp", kHeader}, {"a.cpp", "#include \"s.hpp\"\n" + code}});
    return test::reference_edges(g);
}

/// The certain member calls of `run` to `m` and `pm`, as `S::m`.
std::string called(const std::string& code) {
    const auto all = edges(code);
    std::string out;
    for (std::size_t at = 0; at < all.size();) {
        const auto end = std::min(all.find('\n', at), all.size());
        const auto line = all.substr(at, end - at);
        at = end + 1;
        if (line.find("-calls[") == std::string::npos ||
            !(line.ends_with("::m") || line.ends_with("::pm"))) {
            continue;
        }
        out += (out.empty() ? "" : " ") + line.substr(line.rfind("lib::") + 5);
    }
    return out;
}

std::string in(const std::string& parameters, const std::string& body) {
    return called("namespace lib { void run(" + parameters + ") { " + body + " } }\n");
}

test::Targets call_targets(const test::Files& files, std::string_view caller = "run") {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto& resolver = g.resolver();
    const auto file = resolver.find("main.cpp");
    if (!file) {
        ADD_FAILURE() << "main.cpp is missing";
        return {};
    }
    test::Targets out;
    const auto& facts = resolver.surface(*file);
    for (const auto& edge : resolver.edges(*file)) {
        if (edge.from_def != extract::kNone && edge.to.def != extract::kNone &&
            (edge.kind == graph::EdgeKind::calls ||
             edge.kind == graph::EdgeKind::calls_candidate) &&
            facts.str(facts.defs.qualified_name[edge.from_def]) == caller) {
            if (edge.kind == graph::EdgeKind::calls) {
                EXPECT_EQ(edge.provenance, graph::Provenance::resolved);
                EXPECT_EQ(edge.candidates, 0U);
            }
            const auto line =
                resolver.surface(edge.to.file).defs.name_range[edge.to.def].start_line;
            out.push_back((edge.candidates == 0 ? "" : "? ") +
                          std::string(resolver.path(edge.to.file)) + ":" +
                          std::to_string(line + 1));
        }
    }
    std::ranges::sort(out);
    return out;
}

TEST(CppReceivers, AVariableHasItsDeclaredType) {
    EXPECT_EQ(in("", "S s{}; s.m();"), "S::m");
    EXPECT_EQ(in("const S& s", "s.m();"), "S::m");
    EXPECT_EQ(in("S* const s", "s->m();"), "S::m");
    EXPECT_EQ(in("S** s", "(*s)->m();"), "S::m");
    EXPECT_EQ(in("", "S s[2]; s[0].m();"), "S::m");
    EXPECT_EQ(in("", "S s[2]; for (auto& x : s) x.m();"), "S::m");
}

TEST(CppReceivers, DispatchesConstAndMutableTwins) {
    const std::string cls = "struct P {\n void pq();\n void pq() const;\n};\n";
    const auto targets = [&](std::string_view use) {
        return call_targets({{"main.cpp", cls + std::string(use)}});
    };
    EXPECT_EQ(targets("void run(P& p) { p.pq(); }"), test::Targets{"main.cpp:2"});
    EXPECT_EQ(targets("void run(const P& p) { p.pq(); }"), test::Targets{"main.cpp:3"});
    EXPECT_EQ(targets("void run(P const* p) { p->pq(); }"), test::Targets{"main.cpp:3"});
    EXPECT_EQ(targets("void run(P* const p) { p->pq(); }"), test::Targets{"main.cpp:2"});
    EXPECT_EQ(targets("void run(const P& p) { auto& q = p; q.pq(); }"),
              test::Targets{"main.cpp:3"});
    EXPECT_EQ(targets("void run(P& p) { static_cast<const P&>(p).pq(); }"),
              test::Targets{"main.cpp:3"});
    EXPECT_EQ(targets("void run(const P* p) { const_cast<P*>(p)->pq(); }"),
              test::Targets{"main.cpp:2"});
    EXPECT_EQ(targets("void run(const P& p) { auto q = p; q.pq(); }"), test::Targets{"main.cpp:2"});
}

TEST(CppReceivers, AChainUsesTheSelectedOverloadsReturnType) {
    EXPECT_EQ(called("namespace lib { struct P {\n S pick();\n Other pick() const;\n};\n"
                     "void run(const P& p) { p.pick().m(); } }"),
              "Other::m");
    EXPECT_EQ(called("namespace lib { struct P {\n S pick(int = 0);\n Other pick() const;\n};\n"
                     "void run(P& p) { p.pick(/* no explicit argument */).m(); } }"),
              "S::m");
}

TEST(CppReceivers, OutOfLineBodiesDoNotMergeOverloadTwins) {
    const test::Files files{
        {"p.hpp", "#pragma once\nstruct P {\n void pq();\n void pq() const;\n};\n"},
        {"main.cpp", "#include \"p.hpp\"\nvoid P::pq() {}\nvoid P::pq() const {}\n"
                     "void plain(P& p) { p.pq(); }\n"
                     "void qualified(const P& p) { p.pq(); }\n"}};
    EXPECT_EQ(call_targets(files, "plain"), test::Targets{"main.cpp:2"});
    EXPECT_EQ(call_targets(files, "qualified"), test::Targets{"main.cpp:3"});
}

TEST(CppReceivers, DefaultsBelongToTheMatchingOverload) {
    const test::Files files{
        {"p.hpp", "#pragma once\nstruct P {\n void pq(int = 0);\n void pq(int) const;\n"
                  " void pq() const;\n};\n"},
        {"main.cpp", "#include \"p.hpp\"\nvoid P::pq(int) {}\nvoid P::pq(int) const {}\n"
                     "void P::pq() const {}\nvoid plain(P& p) { p.pq(); }\n"
                     "void qualified(const P& p) { p.pq(); }\n"}};
    EXPECT_EQ(call_targets(files, "plain"), test::Targets{"main.cpp:2"});
    EXPECT_EQ(call_targets(files, "qualified"), test::Targets{"main.cpp:4"});
}

TEST(CppReceivers, UnknownArgumentConversionsAndReceiverQualificationStayCandidates) {
    const std::string code = "struct P {\n void pq(int);\n void pq(double) const;\n};\n"
                             "void run(P& p, float n) { p.pq(n); }\n";
    EXPECT_EQ(call_targets({{"main.cpp", code}}), (test::Targets{"? main.cpp:2", "? main.cpp:3"}));
    const std::string twins = "struct P {\n void pq();\n void pq() const;\n};\n";
    const auto expect_uncertain = [&](const std::string& use) {
        const auto found = edges(twins + use);
        EXPECT_EQ(found.find("a.cpp:run -calls["), std::string::npos) << found;
        EXPECT_NE(found.find("a.cpp:run -calls_candidate[heuristic of 2]-> a.cpp:P::pq"),
                  std::string::npos)
            << found;
    };
    expect_uncertain("using Q = const P;\nvoid run(Q& p) { p.pq(); }\n");
    expect_uncertain("void run(bool b, P& p, const P& q) { (b ? p : q).pq(); }\n");
    expect_uncertain("void run(std::shared_ptr<const P> p) { p->pq(); }\n");
}

TEST(CppReceivers, AConditionalDeclarationIsNotRankedAway) {
    const auto found = edges("struct P {\n void pq() const;\n#if HAS_MUTABLE\n void pq();\n"
                             "#endif\n};\nvoid run(P& p) { p.pq(); }\n");
    EXPECT_EQ(found.find("a.cpp:run -calls["), std::string::npos) << found;
    EXPECT_NE(found.find("a.cpp:run -calls_candidate[heuristic of 2]-> a.cpp:P::pq"),
              std::string::npos)
        << found;
}

TEST(CppReceivers, UnmodeledObjectParametersAndNoViableOverloadStayCandidates) {
    const std::string run = "void run(P& p) { p.pq(); }\n";
    for (const std::string declarations :
         {"void pq() &;\n void pq() const &;\n", "void pq(int);\n void pq(int) const;\n"}) {
        EXPECT_EQ(call_targets({{"main.cpp", "struct P {\n " + declarations + "};\n" + run}}),
                  (test::Targets{"? main.cpp:2", "? main.cpp:3"}));
    }
}

TEST(CppReceivers, AnIneligibleMemberStillHidesTheBaseName) {
    const std::string code = "struct Base { void pq() const; };\n"
                             "struct Child : Base { void pq(); };\n"
                             "void run(const Child& c) { c.pq(); }\n";
    EXPECT_EQ(call_targets({{"main.cpp", code}}), test::Targets{"? main.cpp:2"});
}

// A type's text drops `const` inside template arguments: `Box<const
// int>` reads as `Box<int>`. No edge depends on the difference: a user
// template's receiver is resolved through no specialization (Kept<int> has
// one, so neither spelling is asked), and a standard holder's argument is the
// class it holds either way.
TEST(CppReceivers, AQualifierInATemplateArgumentDecidesNoEdge) {
    EXPECT_EQ(in("", "Kept<const int> k; k.m();"), "");
    EXPECT_EQ(in("", "Kept<int> k; k.m();"), "");
    EXPECT_EQ(in("std::shared_ptr<const S> p", "p->m();"), "S::m");
    EXPECT_EQ(in("const std::vector<const S*>& all", "all[0]->m();"), "S::m");
}

TEST(CppReceivers, AutoHasItsInitializersType) {
    for (const char* body :
         {"auto s = S{}; s.m();", "auto s = S(); s.m();", "auto s = build(); s.m();",
          "auto s = S::make(); s.m();", "auto* s = new S(); s->m();",
          "S o; auto& s = o; auto* p = &s; p->m();",
          "const auto s = std::make_unique<S>(); s->m();",
          "void* v; auto* s = static_cast<S*>(v); s->m();", "S o; auto s = std::move(o); s.m();"}) {
        EXPECT_EQ(in("", body), "S::m") << body;
    }
    EXPECT_EQ(in("", "auto s = unknown(); s.m();"), "");
    EXPECT_EQ(in("bool b", "auto s = b ? S{} : S{}; s.m();"), "");
    EXPECT_EQ(in("", "auto f = [](auto s) { s.m(); };"), "");
}

TEST(CppReceivers, AChainIsFollowedMemberByMember) {
    EXPECT_EQ(in("S& s", "s.part().pm();"), "Part::pm");
    for (const char* body : {"s.field.pm();", "s.ptr->pm();", "s.later().pm();"}) {
        EXPECT_EQ(in("S& s", body), "Part::pm") << body;
    }
    EXPECT_EQ(in("", "build().part().pm();"), "Part::pm");
    EXPECT_EQ(in("S& s", "s.missing().pm();"), "");
    // Through `.` a pointer has no members, and through `->` a value has its
    // class's own operator.
    EXPECT_EQ(in("S& s", "s.ptr.pm();"), "");
    EXPECT_EQ(in("S& s", "s.field->pm();"), "");
}

TEST(CppReceivers, TheStandardLibrarysHoldersGiveWhatTheyHold) {
    for (const char* body : {"p->m();", "(*p).m();", "p.get()->m();"}) {
        EXPECT_EQ(in("std::unique_ptr<S> p", body), "S::m") << body;
    }
    EXPECT_EQ(in("std::unique_ptr<S>& p", "p.m();"), "");
    for (const char* body : {"v[0].m();", "v.at(0).m();", "v.front().m();", "v.back().m();",
                             "for (auto& s : v) s.m();"}) {
        EXPECT_EQ(in("const std::vector<S>& v", body), "S::m") << body;
    }
    EXPECT_EQ(in("std::vector<std::shared_ptr<S>> v", "for (const auto& s : v) { s->m(); }"),
              "S::m");
    EXPECT_EQ(in("std::map<int, S> v", "v[1].m();"), "S::m");
    EXPECT_EQ(in("std::map<int, S> v", "for (auto& s : v) { s.m(); }"), "");
    // What is the library's own is not a candidate either.
    const auto found = edges("namespace lib { void run(std::vector<S> v) { v.m(); } }\n");
    EXPECT_EQ(found.find("a.cpp:lib::run -calls"), std::string::npos) << found;
}

// `::std::` is the same library, spelled from the global namespace.
TEST(CppReceivers, TheGlobalStdIsTheLibraryToo) {
    for (const char* body : {"p->m();", "(*p).m();", "p.get()->m();"}) {
        EXPECT_EQ(in("::std::unique_ptr<S> p", body), "S::m") << body;
    }
    EXPECT_EQ(in("const ::std::vector<S>& v", "v.front().m();"), "S::m");
    EXPECT_EQ(in("", "auto p = ::std::make_unique<S>(); p->m();"), "S::m");
}

// A `default_delete` written out may say its `pointer` is another type: which
// one a `unique_ptr` holds is then not read, for any of them.
TEST(CppReceivers, ASpecializedDefaultDeleterMayNameAnotherPointer) {
    const std::string derived = "namespace lib { struct D : S { void m() const; }; }\n"
                                "namespace std { template <> struct default_delete<lib::S> {\n"
                                "  using pointer = lib::D*; void operator()(lib::D*) const; }; }\n";
    for (const char* body : {"p->m();", "(*p).m();", "p.get()->m();"}) {
        EXPECT_EQ(
            called(derived + "namespace lib { void run(std::unique_ptr<S> p) { " + body + " } }\n"),
            "")
            << body;
        EXPECT_EQ(called("namespace lib { void run(std::unique_ptr<S> p) { " + std::string(body) +
                         " } }\n"),
                  "S::m")
            << body;
    }
    EXPECT_EQ(called(derived + "namespace lib { void run(std::shared_ptr<S> p) { p->m(); } }\n"),
              "S::m");
    // One that another file writes out later reaches the call as well.
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"s.hpp", kHeader},
                   {"a.cpp", "#include \"s.hpp\"\nnamespace lib { void run(std::unique_ptr<S> "
                             "p) { p->m(); } }\n"}});
    EXPECT_NE(test::reference_edges(g).find("-calls[resolved]-> s.hpp:lib::S::m"),
              std::string::npos);
    test::feed(g, "d.hpp", "#pragma once\n#include \"s.hpp\"\n" + derived);
    g.settle();
    const auto found = test::reference_edges(g);
    EXPECT_EQ(found.find("-calls[resolved]-> s.hpp:lib::S::m"), std::string::npos) << found;
}

TEST(CppReceivers, AFieldIsTypedInEveryBodyOfItsClass) {
    const std::string cls =
        "namespace lib { struct W { void in() { s_.m(); } void run(); void on();\n"
        "  S s_; std::unique_ptr<S> p_; }; ";
    // `W::in` and `W::run`, each its own edge.
    EXPECT_EQ(called(cls + "void W::run() { s_.m(); } }\n"), "S::m S::m");
    EXPECT_EQ(called(cls + "void W::run() { this->p_->m(); } }\n"), "S::m S::m");
    EXPECT_EQ(called(cls + "void W::run() { Other s_; s_.m(); } }\n"), "S::m Other::m");
    EXPECT_EQ(called(cls + "struct X : W { void go(); }; void X::go() { s_.m(); } }\n"),
              "S::m S::m");
    EXPECT_EQ(called(cls + "void on(W& w) { w.s_.m(); } }\n"), "S::m S::m");
    EXPECT_EQ(called("namespace lib { struct W { void run();\n#if A\nS s_;\n#else\nOther s_;\n"
                     "#endif\n}; void W::run() { s_.m(); } }\n"),
              "");
}

TEST(CppReceivers, AMemberAndItsBodyOutsideTheClassAreOne) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.cpp", "struct S { int size() const; static S open(); };\n"
                             "int S::size() const { return 0; }\nS S::open() { return S{}; }\n"
                             "int run() { auto s = S::open(); return s.size(); }\n"}});
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("a.cpp:run -calls[resolved]-> a.cpp:S::size"), std::string::npos) << found;
    EXPECT_EQ(found.find("candidate"), std::string::npos) << found;
}

/// `class X;` is indexed as a definition of `X` beside the one with a body.
TEST(CppReceivers, AForwardDeclarationIsNoSecondClass) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.hpp", "#pragma once\nclass S { public: void m(); };\n"
                             "class W { public: void run(); S s_; };\n"},
                   {"fwd.hpp", "#pragma once\nclass S;\nclass W;\nstruct H { W* w; S* s; };\n"},
                   {"other.hpp", "class Other { public: void m(); void run(); };\n"},
                   {"a.cpp", "#include \"a.hpp\"\nvoid W::run() { s_.m(); }\n"},
                   {"c.cpp", "#include \"a.hpp\"\nstruct X : W { void go(); };\n"
                             "void X::go() { this->s_.m(); }\n"},
                   {"b.cpp", "#include \"fwd.hpp\"\n#include \"a.hpp\"\n"
                             "void b(H& h) { h.s->m(); h.w->run(); }\n"}});
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("a.cpp:W::run -calls[resolved]-> a.hpp:S::m"), std::string::npos) << found;
    EXPECT_NE(found.find("c.cpp:X::go -calls[resolved]-> a.hpp:S::m"), std::string::npos) << found;
    EXPECT_NE(found.find("b.cpp:b -calls[resolved]-> a.hpp:S::m"), std::string::npos) << found;
    EXPECT_NE(found.find("b.cpp:b -calls[resolved]-> a.hpp:W::run"), std::string::npos) << found;
    EXPECT_EQ(found.find("candidate"), std::string::npos) << found;
}

TEST(CppReceivers, AnAliasIsTheTypeItStandsFor) {
    const std::string alias = "namespace lib { using Ptr = std::shared_ptr<const S>; using Again = "
                              "Ptr;\nstruct E { Ptr s; }; ";
    EXPECT_EQ(called(alias + "void run(const Again& p) { p->m(); } }\n"), "S::m");
    EXPECT_EQ(called(alias + "} void run(const lib::E& e) { const auto& s = *e.s; s.m(); }\n"),
              "S::m");
    EXPECT_EQ(called(alias + "} void run(lib::Ptr* p) { (*p)->m(); }\n"), "S::m");
    // Two aliases of one name: which is not asked.
    EXPECT_EQ(called(alias + "} namespace b { using Ptr = lib::Other*; void run(Ptr p) { p->m(); } "
                             "}\n"),
              "");
    EXPECT_EQ(called(alias + "template <class Ptr> void run(Ptr p) { p->m(); } }\n"), "");
}

TEST(CppReceivers, AnInnerVariableIsTheOneMeant) {
    EXPECT_EQ(in("S& s", "{ Other s; s.m(); }"), "Other::m");
    EXPECT_EQ(in("Other& s", "{ S s; } s.m();"), "Other::m");
    EXPECT_EQ(in("S& s", "\n#if A\nOther s;\n#endif\ns.m();"), "");
}

TEST(CppReceivers, ATemplatesParameterIsNoType) {
    for (const char* body : {"b.get().m();", "b.held.m();", "b->m();"}) {
        EXPECT_EQ(in("Box<S> b", body), "") << body;
    }
    EXPECT_EQ(called("namespace lib { template <class S> void run(S s) { s.m(); } }\n"), "");
    EXPECT_EQ(in("Kept<int> k", "k.m();"), ""); // written out beside the template
}

TEST(CppReceivers, AHeadersFieldChangedLaterMovesTheCall) {
    const auto header = [](const char* type) {
        return "#pragma once\nstruct S { void m(); }; struct T { void m(); };\nstruct W { void "
               "run(); " +
               std::string(type) + " s_; };\n";
    };
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g, {{"s.hpp", header("S")}, {"a.cpp", "#include \"s.hpp\"\nvoid W::run() { s_.m(); }\n"}});
    EXPECT_NE(test::reference_edges(g).find("W::run -calls[resolved]-> s.hpp:S::m"),
              std::string::npos);
    test::feed(g, "s.hpp", header("T"));
    g.settle();
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("W::run -calls[resolved]-> s.hpp:T::m"), std::string::npos) << found;
    EXPECT_EQ(found.find("S::m"), std::string::npos) << found;
}

TEST(CppReceivers, AHeaderChangedLaterMovesTheCall) {
    const std::string user = "#include \"s.hpp\"\nvoid run() { lib::build().m(); }\n";
    const auto header = [](const char* result) {
        return "#pragma once\nnamespace lib { struct S { void m(); }; struct T { void m(); };\n" +
               std::string(result) + " build(); }\n";
    };
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"s.hpp", header("S")}, {"a.cpp", user}});
    EXPECT_NE(test::reference_edges(g).find("run -calls[resolved]-> s.hpp:lib::S::m"),
              std::string::npos);
    test::feed(g, "s.hpp", header("T"));
    g.settle();
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("run -calls[resolved]-> s.hpp:lib::T::m"), std::string::npos) << found;
    EXPECT_EQ(found.find("S::m"), std::string::npos) << found;
}

} // namespace
