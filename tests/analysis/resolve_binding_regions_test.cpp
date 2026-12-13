// A typed name declared in a closure or a block types only the uses in it.
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

struct Shadow {
    std::string path;
    /// `outer` is bound to a type nothing here knows, then shadowed in a
    /// closure by a Router: only the closure's use is the Router's.
    std::string unknown_outside;
    /// The outer name is a Mux, the closure's a Router.
    std::string typed_outside;
};

std::string edges(const std::string& path, const std::string& source) {
    graph::CodeGraph g;
    test::load(g, {{path, source}});
    return test::reference_edges(g);
}

const std::vector<Shadow>& shadows() {
    static const std::string go = "package p\n\ntype Mux struct{}\n\nfunc (m *Mux) Get() {}\n\n"
                                  "type Router struct{}\n\nfunc (r *Router) Get() {}\n\n";
    static const std::string ts = "class Mux { get() {} }\nclass Router { get() {} }\n";
    static const std::string java = "class Mux { void get() {} }\nclass Router { void get() {} }\n";
    static const std::string kt = "class Mux { fun get() {} }\nclass Router { fun get() {} }\n";
    static const std::vector<Shadow> all{
        {"a.go",
         go + "func use() {\n\tr := load()\n\teach(func(r Router) { other() })\n\tr.Get()\n}\n",
         go + "func use() {\n\tr := Mux{}\n\teach(func(r Router) { r.Get() })\n}\n"},
        {"a.ts",
         ts + "function use() { const r = load(); each((r: Router) => other()); r.get(); }\n",
         ts + "function use() { const r = new Mux(); each((r: Router) => r.get()); }\n"},
        {"A.java",
         java +
             "class A { void use() { var r = load(); each((Router r) -> other()); r.get(); } }\n",
         java +
             "class A { void use() { { Mux r = load(); } for (Router r : all) { r.get(); } } }\n"},
        {"a.kt", kt + "fun use() { val r = load()\n each { r: Router -> other() }\n r.get() }\n",
         kt + "fun use() { val r: Mux = load()\n each { r: Router -> r.get() }\n }\n"}};
    return all;
}

TEST(BindingRegions, AClosuresParameterDoesNotTypeTheNameOutside) {
    for (const auto& s : shadows()) {
        const auto found = edges(s.path, s.unknown_outside);
        for (const std::string edge :
             {"calls[heuristic]", "calls[resolved]", "calls[name_unique]"}) {
            EXPECT_EQ(found.find(edge + "-> " + s.path + ":Router"), std::string::npos)
                << s.path << "\n"
                << found;
        }
    }
}

TEST(BindingRegions, TheInnermostDeclarationWins) {
    for (const auto& s : shadows()) {
        const auto found = edges(s.path, s.typed_outside);
        const auto method = s.path == "a.go" ? "Router.Get" : "Router.get";
        EXPECT_NE(found.find("]-> " + s.path + ":" + method + "\n"), std::string::npos)
            << s.path << "\n"
            << found;
        EXPECT_EQ(found.find("candidate"), std::string::npos) << s.path << "\n" << found;
        EXPECT_EQ(found.find("-> " + s.path + ":Mux."), std::string::npos) << s.path << "\n"
                                                                           << found;
    }
}

TEST(BindingRegions, EachClosuresParameterIsItsOwn) {
    const std::string types = "class Repo { public void Find() {} public void Only() {} }\n"
                              "class Cache { public void Find() {} public void Only() {} }\n";
    const auto found = edges("A.cs", types + "class A {\n  void M() {\n"
                                             "    Run((Repo repo) => repo.Find());\n"
                                             "    Run((Cache repo) => repo.Only());\n  }\n}\n");
    EXPECT_NE(found.find("-calls[heuristic]-> A.cs:Repo.Find\n"), std::string::npos) << found;
    EXPECT_NE(found.find("-calls[heuristic]-> A.cs:Cache.Only\n"), std::string::npos) << found;
    EXPECT_EQ(found.find("A.cs:Cache.Find"), std::string::npos) << found;
    EXPECT_EQ(found.find("A.cs:Repo.Only"), std::string::npos) << found;
}

TEST(BindingRegions, AnAssignmentInAClosureTypesTheOuterName) {
    const auto found =
        edges("a.ts", "class App { get() {} }\nclass Other { get() {} }\n"
                      "function use() { let app; before(() => { app = new App(); });\n"
                      "  it(() => { app.get(); }); }\n");
    EXPECT_NE(found.find("a.ts:use -calls[resolved]-> a.ts:App.get\n"), std::string::npos) << found;
}

} // namespace
