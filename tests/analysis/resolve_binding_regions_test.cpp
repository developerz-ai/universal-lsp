// A typed name declared in a closure or a block types only the uses in it.
#include "project.hpp"

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <string_view>
#include <utility>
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
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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
    EXPECT_NE(found.find("-calls[resolved]-> A.cs:Repo.Find\n"), std::string::npos) << found;
    EXPECT_NE(found.find("-calls[resolved]-> A.cs:Cache.Only\n"), std::string::npos) << found;
    EXPECT_EQ(found.find("A.cs:Cache.Find"), std::string::npos) << found;
    EXPECT_EQ(found.find("A.cs:Repo.Only"), std::string::npos) << found;
}

/// Whose `get` the last `r.get()` of a Java method calls, where `r` is also a Mux field.
std::string java_get(const std::string& body) {
    const auto found =
        edges("A.java", "class Mux { void get() {} }\nclass Router { void get() {} }\n"
                        "class A { Mux r; void use(Object o) { " +
                            body + " r.get(); } }\n");
    const std::string call = "A.java:A.use -calls";
    std::string out;
    for (auto at = found.find(call); at != std::string::npos; at = found.find(call, at + 1)) {
        const auto line = found.substr(at, found.find('\n', at) - at);
        out += line.substr(line.find('[')) + "\n";
    }
    return out;
}

TEST(BindingRegions, JavaBindingsEndWithTheirStatement) {
    // `resolved` where Tier 3 proves the receiver's type (a declared local, a
    // declared field read outside any pattern or resource); `heuristic` where
    // only the binding region does (a catch or pattern variable).
    const std::string field = "[heuristic]-> A.java:Mux.get\n";
    const std::string local = "[heuristic]-> A.java:Router.get\n";
    const std::string typed_field = "[resolved]-> A.java:Mux.get\n";
    const std::string typed_local = "[resolved]-> A.java:Router.get\n";
    EXPECT_EQ(java_get(""), typed_field);
    EXPECT_EQ(java_get("for (Router r = load(); ok(); ) { }"), typed_field);
    EXPECT_EQ(java_get("for (Router r = load(); ok(); )"), typed_local);
    EXPECT_EQ(java_get("try (Router r = load()) { }"), typed_field);
    EXPECT_EQ(java_get("try (Router r = load()) { } finally { r.get(); }"), typed_field);
    EXPECT_EQ(java_get("try (Router r = load()) { r.get(); } finally { }"),
              typed_field + typed_local)
        << "the body sees the resource, what follows the field";
    EXPECT_EQ(java_get("if (o instanceof Router r) { } else"), field);
    EXPECT_EQ(java_get("if (o instanceof Router r) { }"), field);
    EXPECT_EQ(java_get("if (o instanceof Router r)"), local);
    EXPECT_EQ(java_get("if (!(o instanceof Router r)) { return; }"), local);
    EXPECT_EQ(java_get("switch (o) { case Router r -> { } default -> { } }"), field);
    EXPECT_EQ(java_get("Router r = load();"), typed_local);
    EXPECT_EQ(java_get("try { } catch (Router r) { }"), typed_field);
    EXPECT_EQ(java_get("try { } catch (Router r) { r.get(); }"), local + typed_field);
}

TEST(BindingRegions, AJavaPatternTypesOnlyWhatItsMatchProves) {
    const std::string field = "[heuristic]-> A.java:Mux.get\n";
    const std::string local = "[heuristic]-> A.java:Router.get\n";
    const auto uncertain = [](const std::string& body) {
        const auto found = java_get(body);
        return found.find("[heuristic]") == std::string::npos &&
               found.find("[resolved]") == std::string::npos;
    };
    // Proven: the match holds at the last `r.get()`.
    EXPECT_EQ(java_get("if (!(o instanceof Router r) || ok()) return;"), local);
    EXPECT_EQ(java_get("if (!(o instanceof Router r && ok())) { log(); throw x; }"), local);
    EXPECT_EQ(java_get("while (ok() && o instanceof Router r)"), local);
    EXPECT_EQ(java_get("boolean b = o instanceof Router r &&"), local);
    // Not: the field may be meant, so nothing is certain.
    EXPECT_TRUE(uncertain("if (!(o instanceof Router r)) { }"));
    EXPECT_TRUE(uncertain("if (!(o instanceof Router r)) { log(); }"));
    EXPECT_TRUE(uncertain("if (!(o instanceof Router r))"));
    EXPECT_TRUE(uncertain("if (o instanceof Router r) { } else { return; }"));
    EXPECT_TRUE(uncertain("while (ok()) if (!(o instanceof Router r)) continue;"));
    EXPECT_TRUE(uncertain("while (!(o instanceof Router r)) { }"));
    EXPECT_TRUE(uncertain("boolean b = !(o instanceof Router r) &&"));
    // The field: the pattern is not in scope there.
    EXPECT_EQ(java_get("if (o instanceof Router r || ok())"), field);
    EXPECT_EQ(java_get("if (o instanceof Router r || ok()) { }"), field);
    EXPECT_EQ(java_get("while (o instanceof Router r) { }"), field);
    EXPECT_EQ(java_get("if (!(o instanceof Router r) && ok()) return;"), field);
}

// #256: where a negated match fails, it holds: the `else` has the pattern, and
// what follows too when the `then` cannot complete.
TEST(BindingRegions, ANegatedJavaPatternTypesItsElse) {
    const std::string field = "[heuristic]-> A.java:Mux.get\n";
    const std::string local = "[heuristic]-> A.java:Router.get\n";
    EXPECT_EQ(java_get("if (!(o instanceof Router r)) { } else"), local);
    EXPECT_EQ(java_get("if (!(o instanceof Router r)) { log(); } else { r.get(); }"),
              local + "[heuristic of 2]-> A.java:Mux.get\n[heuristic of 2]-> A.java:Router.get\n")
        << "the `else` has it; after the statement the match is unknown";
    EXPECT_EQ(java_get("if (!(o instanceof Router r)) { } else if (ok())"), local);
    EXPECT_EQ(java_get("if (!(o instanceof Router r)) { return; } else { }"), local);
    EXPECT_EQ(java_get("if (!(o instanceof Router r) || ok()) { } else"), local);
    EXPECT_EQ(java_get("Object x = !(o instanceof Router r) ? null :"), local);
    // Not matched for certain in the `else`: there `r` is the field.
    EXPECT_EQ(java_get("if (!(o instanceof Router r) && ok()) { } else"), field);
}

TEST(BindingRegions, AKotlinCatchParameterEndsWithItsBlock) {
    const std::string types = "class Mux { fun get() {} }\nclass Router { fun get() {} }\n";
    const auto found = edges("a.kt", types + "class A { val r: Mux = load()\n fun use() {\n"
                                             "  try { work() } catch (r: Router) { }\n  r.get()\n"
                                             " }\n}\n");
    EXPECT_EQ(found.find("-> a.kt:Router.get"), std::string::npos) << found;
    EXPECT_NE(found.find("calls[resolved]-> a.kt:Mux.get"), std::string::npos) << found;
}

TEST(BindingRegions, AVarIsTheWholeFunctions) {
    const std::string types = "class Mux { get() {} }\nclass Router { get() {} }\n";
    const auto certain = [&](const std::string& use) {
        const auto found = edges("a.ts", types + use);
        return found.find("calls[resolved]-> a.ts:Router.get\n") != std::string::npos ||
               found.find("calls[heuristic]-> a.ts:Router.get\n") != std::string::npos;
    };
    EXPECT_TRUE(certain("function use() { if (ok) { var r = new Router(); } r.get(); }\n"));
    EXPECT_FALSE(certain("function use() { if (ok) { let r = new Router(); } r.get(); }\n"));
    EXPECT_FALSE(certain("function use() { on(() => { { var r = new Router(); } }); r.get(); }\n"));
}

TEST(BindingRegions, AnAssignmentGoesToTheInnermostDeclarationAroundIt) {
    // The regions of one name nest, follow each other and end before the use;
    // `s` and the other function's `r` share neither.
    const auto f = test::extract(
        "typescript", "function use() {\n"
                      "  { let r: A = a(); r = new B(); { let r: C = c(); r = new D(); }\n"
                      "    r = new E(); }\n"
                      "  { let r: F = f(); let s: G = g(); s = new H(); r = new I(); }\n"
                      "  r = new J();\n}\n"
                      "function other() { { let r: K = k(); r = new L(); } r = new M(); }\n");
    const auto region = [&](std::string_view type) {
        for (std::uint32_t i = 0; i < f.bindings.size(); ++i) {
            if (f.str(f.bindings.type[i]) == type) {
                return std::pair(f.bindings.region[i].begin, f.bindings.region[i].end);
            }
        }
        ADD_FAILURE() << "no binding to " << type;
        return std::pair(0U, 0U);
    };
    const std::pair none(0U, 0U);
    EXPECT_NE(region("A"), none);
    EXPECT_EQ(region("B"), region("A"));
    EXPECT_NE(region("C"), region("A"));
    EXPECT_EQ(region("D"), region("C"));
    EXPECT_EQ(region("E"), region("A"));
    EXPECT_EQ(region("I"), region("F"));
    EXPECT_EQ(region("H"), region("G"));
    EXPECT_EQ(region("J"), none);
    EXPECT_EQ(region("L"), region("K"));
    EXPECT_EQ(region("M"), none);
}

TEST(BindingRegions, ManyAssignmentsAreSweptOnce) {
    // Ten thousand blocks of typed declarations and as many assignments, of one name
    // in one function and of another name in each block.
    std::string text = "function use() {\n";
    for (int i = 0; i < 10000; ++i) {
        const auto n = std::to_string(i);
        text += "{ let r: A = a(); r = new B(); let s" + n + ": A = a(); s" + n + " = new B(); }\n";
    }
    const auto f = test::extract("typescript", text + "}\n");
    ASSERT_EQ(f.bindings.region.size(), 60000U); // `new B()` binds as a write and as a construction
    for (std::uint32_t i = 0; i < f.bindings.size(); ++i) {
        const auto region = f.bindings.region[i]; // the block on its line
        ASSERT_EQ(text.substr(region.begin, 10), "{ let r: A") << i;
        ASSERT_EQ(region.end, text.find('\n', region.begin)) << i;
    }
    // Each block has its own six.
    std::set<std::uint32_t> blocks;
    for (const auto& region : f.bindings.region) {
        blocks.insert(region.begin);
    }
    EXPECT_EQ(blocks.size(), 10000U);
}

TEST(BindingRegions, AnAssignmentInAClosureTypesTheOuterName) {
    const auto found =
        edges("a.ts", "class App { get() {} }\nclass Other { get() {} }\n"
                      "function use() { let app; before(() => { app = new App(); });\n"
                      "  it(() => { app.get(); }); }\n");
    EXPECT_NE(found.find("a.ts:use -calls[resolved]-> a.ts:App.get\n"), std::string::npos) << found;
}

} // namespace
