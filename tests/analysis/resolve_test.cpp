// Incremental resolution and materialization: stable node ids under edits,
// re-resolution limited to dependents (counter assertions), no orphaned
// edges, and the ADR 0010 candidate cap holding in linear work.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using graph::GraphId;

std::map<std::string, GraphId> node_ids(const CodeGraph& g, const std::string& path) {
    std::map<std::string, GraphId> out;
    const auto id = g.resolver().find(path);
    const auto& f = g.resolver().facts(*id);
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        out[std::string(f.str(f.defs.qualified_name[d]))] = g.materializer().node({*id, d});
    }
    return out;
}

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

TEST(Resolve, CSharpTypeAliasUsesTheQualifiedDeclaration) {
    CodeGraph g;
    test::load(g, {{"program.cs", "using Alias = Shapes.Circle; class Program { "
                                  "Alias Build() => new Alias(); }"},
                   {"other.cs", "namespace Other; class Circle {}"},
                   {"braced.cs", "namespace Braced { class Circle {} }"},
                   {"use.cs", "using Alias = Braced.Circle; class Uses { "
                              "Alias Build() => new Alias(); }"}});
    EXPECT_FALSE(has_edge(g, "program.cs -imports[resolved]-> other.cs"));
    EXPECT_TRUE(has_edge(g, "use.cs -imports[resolved]-> braced.cs")) << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "use.cs:Uses.Build -instantiates[resolved]-> braced.cs:Braced.Circle"))
        << test::reference_edges(g);

    test::load(g, {{"implementation.cs", "namespace Shapes; class Circle {}"}});
    EXPECT_TRUE(has_edge(g, "program.cs -imports[resolved]-> implementation.cs"))
        << test::reference_edges(g);
    EXPECT_TRUE(
        has_edge(g, "program.cs:Program.Build -instantiates[resolved]-> implementation.cs:Circle"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "program.cs -imports[resolved]-> other.cs"));
}

TEST(Resolve, CSharpAliasesBelongToTheirNamespace) {
    CodeGraph g;
    test::load(g, {{"shapes.cs", "namespace Shapes { class Circle {} class Square {} }"},
                   {"program.cs", "namespace One { using T = Shapes.Circle; "
                                  "class First { T Make() => new T(); } } "
                                  "namespace Two { using T = Shapes.Square; "
                                  "class Second { T Make() => new T(); } }"}});
    EXPECT_TRUE(has_edge(g, "program.cs:One.First.Make -instantiates[resolved]-> "
                            "shapes.cs:Shapes.Circle"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "program.cs:Two.Second.Make -instantiates[resolved]-> "
                            "shapes.cs:Shapes.Square"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, "program.cs:Two.Second.Make -instantiates[resolved]-> "
                             "shapes.cs:Shapes.Circle"))
        << test::reference_edges(g);
}

TEST(Resolve, ElixirListImplementationsOwnTheSameBodyCalls) {
    CodeGraph g;
    test::load(g, {{"impl.ex", "defmodule Helper do\n  def value(), do: 1\nend\n"
                               "defimpl Proto, for: [Thing, Other] do\n"
                               "  def run(), do: Helper.value()\nend\n"}});
    for (const auto name : {"Thing", "Other"}) {
        EXPECT_TRUE(has_edge(g, "impl.ex:Proto." + std::string(name) +
                                    ".run -calls[resolved]-> impl.ex:Helper.value"))
            << test::reference_edges(g);
    }
}

// Every edge in the graph is one some live file owns, and vice versa.
void expect_no_orphans(const CodeGraph& g) {
    std::size_t owned = 0;
    for (resolve::FileId f = 0; f < g.resolver().file_end(); ++f) {
        if (g.resolver().live(f)) {
            owned += g.resolver().edges(f).size();
        }
    }
    EXPECT_EQ(g.sink().edge_count(), owned);
}

const std::string kA = "def f():\n    return 1\n\n\ndef g():\n    return 2\n\n\n"
                       "class C:\n    def run(self):\n        return f()\n";

class EditStability : public ::testing::Test {
protected:
    void SetUp() override {
        test::load(g_, {{"a.py", kA},
                        {"b.py", "from a import f\n\n\ndef use_f():\n    return f()\n"},
                        {"c.py", "from a import g\n\n\ndef use_g():\n    return g()\n"},
                        {"e.py", "def use_h():\n    return h()\n"}});
        before_ = node_ids(g_, "a.py");
        resolved_ = g_.resolver().stats().files_resolved;
    }

    std::uint64_t resolved_since() {
        const auto now = g_.resolver().stats().files_resolved;
        const auto delta = now - resolved_;
        resolved_ = now;
        return delta;
    }

    CodeGraph g_;
    std::map<std::string, GraphId> before_;
    std::uint64_t resolved_ = 0;
};

TEST_F(EditStability, MovingAFunctionFortyLinesKeepsEveryIdAndResolvesOnlyItsFile) {
    const auto edges_before = g_.dump_edges();
    const auto added = g_.materializer().stats().edges_added;
    test::feed(g_, "a.py", std::string(40, '\n') + kA);
    g_.settle();
    EXPECT_EQ(node_ids(g_, "a.py"), before_);
    EXPECT_EQ(resolved_since(), 1U) << "only a.py itself re-resolves";
    EXPECT_EQ(g_.dump_edges(), edges_before);
    EXPECT_EQ(g_.materializer().stats().edges_added, added) << "an unchanged edge keeps its id";
}

TEST_F(EditStability, RenamingASiblingKeepsTheOthersAndResolvesOnlyItsDependents) {
    std::string renamed = kA;
    renamed.replace(renamed.find("def g"), 5, "def g2");
    test::feed(g_, "a.py", renamed);
    g_.settle();
    auto after = node_ids(g_, "a.py");
    EXPECT_EQ(after["f"], before_["f"]);
    EXPECT_EQ(after["C"], before_["C"]);
    EXPECT_EQ(after["C.run"], before_["C.run"]);
    EXPECT_FALSE(after.contains("g"));
    EXPECT_NE(after["g2"], before_["g"]);
    EXPECT_EQ(resolved_since(), 2U) << "a.py and c.py (it consulted `g`); b.py untouched";
    EXPECT_FALSE(has_edge(g_, "c.py:use_g -calls[resolved]-> a.py:g"));
    expect_no_orphans(g_);
}

TEST_F(EditStability, AddingAFileRetriesParkedReferencesOnly) {
    EXPECT_GE(g_.resolver().stats().parked, 1U);
    test::feed(g_, "d.py", "def h():\n    return 3\n");
    g_.settle();
    EXPECT_EQ(node_ids(g_, "a.py"), before_);
    EXPECT_EQ(resolved_since(), 2U) << "d.py and e.py (parked on `h`)";
    EXPECT_TRUE(has_edge(g_, "e.py:use_h -calls[name_unique]-> d.py:h"));
}

TEST_F(EditStability, RemovingATargetCutsItsInEdgesWithoutOrphans) {
    test::feed(g_, "d.py", "def h():\n    return 3\n");
    g_.settle();
    g_.remove("d.py");
    g_.settle();
    EXPECT_FALSE(has_edge(g_, "e.py:use_h -calls[name_unique]-> d.py:h"));
    expect_no_orphans(g_);
    EXPECT_GE(g_.resolver().stats().parked, 1U) << "e.py's reference is parked again";
}

TEST(Resolve, AmbiguousNamesBecomeCappedCandidateEdges) {
    std::map<std::string, std::string> files;
    for (int i = 0; i < 5; ++i) {
        files["m" + std::to_string(i) + ".py"] =
            "class K" + std::to_string(i) + ":\n    def run(self):\n        pass\n";
    }
    files["main.py"] = "def go(x):\n    x.run()\n";
    CodeGraph g;
    test::load(g, files);
    int candidates = 0;
    for (const auto& line : g.dump_edges()) {
        if (line.starts_with("main.py:go -calls_candidate[heuristic of 5]-> ")) {
            ++candidates;
        }
        EXPECT_EQ(line.find("main.py:go -calls["), std::string::npos) << line;
    }
    EXPECT_EQ(candidates, 5);
}

// A file that imported one stem twice and now imports it once still depends
// on that stem: when the file it names appears, the importer re-resolves.
TEST(Resolve, DroppingADuplicateImportKeepsTheStemsDependent) {
    CodeGraph g;
    test::load(g, {{"a.py", "import b\nimport b\n"}});
    test::feed(g, "a.py", "import b\n");
    g.settle();
    test::feed(g, "b.py", "def x():\n    return 1\n");
    g.settle();
    EXPECT_TRUE(has_edge(g, "a.py -imports[resolved]-> b.py")) << test::reference_edges(g);
}

// Provenance and the candidate count travel in an edge's tag: a property
// record per edge cost the cache more than the topology (32 B each, plus its
// key string), and the committer's heap a property column.
TEST(Resolve, AnEdgeStoresNoPropertyForItsProvenanceOrCandidates) {
    std::map<std::string, std::string> files;
    for (int i = 0; i < 3; ++i) {
        files["m" + std::to_string(i) + ".py"] =
            "class K" + std::to_string(i) + ":\n    def run(self):\n        pass\n";
    }
    files["main.py"] = "from m0 import K0\n\n\ndef go(x):\n    x.run()\n    K0()\n";
    CodeGraph g;
    test::load(g, files);
    const auto* raw = g.sink().raw();
    std::size_t candidate_edges = 0;
    for (resolve::FileId f = 0; f < g.resolver().file_end(); ++f) {
        const auto& facts = g.resolver().facts(f);
        for (std::uint32_t d = 0; d <= facts.defs.size(); ++d) {
            const auto node =
                g.materializer().node({f, d == facts.defs.size() ? extract::kNone : d});
            for (const auto e : g.sink().out_edges(node)) {
                std::int64_t value = 0;
                for (const char* key : {"provenance", "candidates"}) {
                    EXPECT_EQ(graph_lite_get_int(raw, GRAPH_LITE_EDGE, e, key, &value),
                              GRAPH_LITE_ERR_NOT_FOUND)
                        << key << " stored on edge " << e;
                }
                candidate_edges += g.sink().edge(e).candidates == 3 ? 1U : 0U;
            }
        }
    }
    EXPECT_EQ(candidate_edges, 3U);
    EXPECT_TRUE(has_edge(g, "main.py:go -calls_candidate[heuristic of 3]-> m0.py:K0.run"));
}

// 100 classes, each with run(), each calling self.run(); a caller with 100
// untyped `x.run()` calls. Same-name ambiguity must stay linear.
std::uint64_t adversarial(int classes, CodeGraph& g) {
    std::map<std::string, std::string> files;
    std::string caller = "def go(xs):\n";
    for (int i = 0; i < classes; ++i) {
        files["k" + std::to_string(i) + ".py"] =
            "class K" + std::to_string(i) + ":\n    def run(self):\n        self.run()\n";
        caller += "    xs[" + std::to_string(i) + "].run()\n";
    }
    files["caller.py"] = caller;
    test::load(g, files);
    return g.resolver().stats().candidates_examined;
}

TEST(Resolve, HundredSameNamedMethodsStayCappedAndLinear) {
    CodeGraph g;
    const auto examined = adversarial(100, g);
    const auto stats = g.resolver().stats();
    EXPECT_EQ(stats.over_cap, 100U) << "every untyped x.run() is over the cap";
    EXPECT_EQ(stats.candidate_edges, 0U) << "no fan-out past the cap";
    for (int i = 0; i < 100; ++i) {
        EXPECT_TRUE(has_edge(g, "k" + std::to_string(i) + ".py:K" + std::to_string(i) +
                                    ".run -calls[resolved]-> k" + std::to_string(i) + ".py:K" +
                                    std::to_string(i) + ".run"));
    }
    // Work per reference is bounded by 4 x cap whatever the bucket size.
    EXPECT_LE(examined, 200U * 4 * resolve::kCandidateCap);

    CodeGraph bigger;
    const auto examined_400 = adversarial(400, bigger);
    EXPECT_LE(examined_400, 4 * examined + 400U * 4) << "4x the classes, at most ~4x the work";
}

// `T::m()` names T's m. An external or unresolved T, or a T without an m, is
// unknown: never a candidate for some other type's same-name method.
TEST(Resolve, QualifiedCallsNeverFanOutToOtherTypes) {
    CodeGraph g;
    test::load(g, {{"main.rs", "struct User { name: String }\n"
                               "struct Admin;\n"
                               "impl User {\n"
                               "    fn new() -> User { User { name: String::new() } }\n"
                               "    fn var() -> u8 { 0 }\n"
                               "}\n"
                               "fn main() {\n"
                               "    let u = User::new();\n"
                               "    let a = Admin::new();\n"
                               "    let p = env::var(\"PORT\");\n"
                               "}\n"}});
    for (const auto& line : g.dump_edges()) {
        EXPECT_EQ(line.find("_candidate"), std::string::npos) << line;
    }
    EXPECT_TRUE(has_edge(g, "main.rs:main -calls[resolved]-> main.rs:User::new"));
    EXPECT_GE(g.resolver().stats().parked, 3U) << "String::new, Admin::new, env::var";
}

// `Geo.Circle.area()` hangs off Geo.Circle, not off whatever `Circle` the
// enclosing module can see: the tail of a chain is never the receiver alone.
TEST(Resolve, AModulePathReceiverIsLookedUpWhole) {
    CodeGraph g;
    test::load(g,
               {{"lib/shapes/circle.ex", "defmodule Shapes.Circle do\n  def area(c), do: c\nend\n"},
                {"lib/shapes.ex", "defmodule Shapes do\n"
                                  "  def here(s), do: Shapes.Circle.area(s)\n"
                                  "  def elsewhere(s), do: Geo.Circle.area(s)\n"
                                  "end\n"}});
    EXPECT_TRUE(has_edge(
        g, "lib/shapes.ex:Shapes.here -calls[resolved]-> lib/shapes/circle.ex:Shapes.Circle.area"))
        << test::reference_edges(g);
    for (const auto& line : g.dump_edges()) {
        EXPECT_EQ(line.find("Shapes.elsewhere -calls"), std::string::npos) << line;
    }
}

// `other.repo.find()` is not `repo.find()`: a local `repo` of another type
// must not type the chain's tail. `this.repo` is the field, and stays typed.
TEST(Resolve, AVariableChainsTailIsNotALocalBinding) {
    CodeGraph g;
    test::load(g, {{"A.java", "class Repo { void find() {} }\n"
                              "class Cache { void find() {} }\n"
                              "class A {\n"
                              "  Repo repo;\n"
                              "  void f(Other other) {\n"
                              "    Cache repo = new Cache();\n"
                              "    other.repo.find();\n"
                              "  }\n"
                              "  void g() { this.repo.find(); }\n"
                              "}\n"}});
    EXPECT_FALSE(has_edge(g, "A.java:A.f -calls[heuristic]-> A.java:Cache.find"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "A.java:A.g -calls[heuristic]-> A.java:Repo.find"))
        << test::reference_edges(g);
}

// Two lambdas of one method bind `repo` to different types: a lambda is no
// def, so both bindings share the method's scope and neither may type the
// other's calls. Unknown, not the first one's type.
TEST(Resolve, SameScopeBindingsThatDisagreeTypeNothing) {
    CodeGraph g;
    test::load(g, {{"A.cs", "class Repo { public void Find() {} }\n"
                            "class Cache { public void Find() {} }\n"
                            "class A {\n"
                            "  void M() {\n"
                            "    Run((Repo repo) => repo.Find());\n"
                            "    Run((Cache repo) => repo.Find());\n"
                            "  }\n"
                            "}\n"}});
    for (const auto* line : {"A.cs:A.M -calls[heuristic]-> A.cs:Repo.Find",
                             "A.cs:A.M -calls[heuristic]-> A.cs:Cache.Find"}) {
        EXPECT_FALSE(has_edge(g, line)) << test::reference_edges(g);
    }
    // The calls survive, untyped: both Finds stay candidates.
    for (const auto* line : {"A.cs:A.M -calls_candidate[heuristic of 2]-> A.cs:Repo.Find",
                             "A.cs:A.M -calls_candidate[heuristic of 2]-> A.cs:Cache.Find"}) {
        EXPECT_TRUE(has_edge(g, line)) << test::reference_edges(g);
    }
}

TEST(Resolve, MalformedBuildFileIsAConfigErrorAndIsIgnored) {
    CodeGraph g;
    const auto r = g.set_config("tsconfig.json", "{ not json");
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), ulsp::core::ErrorCode::config);
    EXPECT_NE(std::string(r.error().what()).find("tsconfig.json"), std::string::npos);
}

TEST(Resolve, ExternalImportsAreNotParked) {
    CodeGraph g;
    test::load(g, {{"a.ts", "import { readFile } from \"fs\";\nreadFile(\"x\");\n"}});
    const auto stats = g.resolver().stats();
    EXPECT_EQ(stats.external, 1U);
    EXPECT_EQ(stats.parked, 0U);
}

// plugins/ruby and plugins/lua resolve through their `imports.resolvers` tables.
TEST(Resolve, PluginResolversDoNotAppendASuffixTheSpecHas) {
    CodeGraph g;
    test::load(g, {{"lib/shapes.rb", "module Shapes\nend\n"},
                   {"app.rb", "require \"shapes.rb\"\nrequire \"shapes\"\n"}});
    EXPECT_TRUE(has_edge(g, "app.rb -imports[resolved]-> lib/shapes.rb"));
    EXPECT_EQ(g.resolver().stats().external, 0U);
}

TEST(Resolve, PluginResolversFallBackToTheRequiringFilesDir) {
    CodeGraph g;
    test::load(g, {{"pkg/util.lua", "local M = {}\nfunction M.f() end\nreturn M\n"},
                   {"pkg/main.lua", "local util = require(\"util\")\nutil.f()\n"}});
    EXPECT_TRUE(has_edge(g, "pkg/main.lua -imports[resolved]-> pkg/util.lua"));
}

TEST(Resolve, ChangingConfigReResolvesImports) {
    CodeGraph g;
    test::load(g, {{"src/lib/x.ts", "export function x() {}\n"},
                   {"src/a.ts", "import { x } from \"@lib/x\";\nx();\n"}});
    EXPECT_FALSE(has_edge(g, "src/a.ts -calls[resolved]-> src/lib/x.ts:x"));
    (void)g
        .set_config("tsconfig.json", R"({"compilerOptions": {"paths": {"@lib/*": ["src/lib/*"]}}})")
        .value();
    g.settle();
    EXPECT_TRUE(has_edge(g, "src/a.ts -calls[resolved]-> src/lib/x.ts:x"));
}

TEST(Resolve, ReExportsAreFollowedAndTheirEditsReResolveImporters) {
    CodeGraph g;
    test::load(g, {{"src/x.ts", "export function x() {}\n"},
                   {"src/index.ts", "export function other() {}\n"},
                   {"src/a.ts", "import { x } from \"./index\";\nx();\n"}});
    EXPECT_FALSE(has_edge(g, "src/a.ts -calls[resolved]-> src/x.ts:x"));
    test::feed(g, "src/index.ts", "export * from \"./x\";\nexport function other() {}\n");
    g.settle();
    EXPECT_TRUE(has_edge(g, "src/a.ts -calls[resolved]-> src/x.ts:x"))
        << "a barrel that starts re-exporting re-resolves its importers";
    test::feed(g, "src/index.ts", "export { other } from \"./x\";\nexport function other() {}\n");
    g.settle();
    EXPECT_FALSE(has_edge(g, "src/a.ts -calls[resolved]-> src/x.ts:x"))
        << "`x` is no longer re-exported: never a stale edge";
    expect_no_orphans(g);
}

TEST(Resolve, AReExportedFileThatAppearsLaterIsPickedUp) {
    CodeGraph g;
    test::load(g, {{"src/index.ts", "export * from \"./late\";\n"},
                   {"src/a.ts", "import { late } from \"./index\";\nlate();\n"}});
    EXPECT_FALSE(has_edge(g, "src/a.ts -calls[resolved]-> src/late.ts:late"));
    test::feed(g, "src/late.ts", "export function late() {}\n");
    g.settle();
    EXPECT_TRUE(has_edge(g, "src/a.ts -calls[resolved]-> src/late.ts:late"));
}

TEST(Resolve, ReExportCyclesEndWithoutAnEdge) {
    CodeGraph g;
    test::load(g, {{"src/p.ts", "export * from \"./q\";\n"},
                   {"src/q.ts", "export * from \"./p\";\n"},
                   {"src/a.ts", "import { nope } from \"./p\";\nnope();\n"}});
    EXPECT_GE(g.resolver().stats().parked, 1U);
}

TEST(Resolve, CppQualifiedCallsAreLookedUpFromTheEnclosingNamespaces) {
    CodeGraph g;
    test::load(g, {{"a.hpp", "namespace ulsp::cache {\nint dir();\n}\n"},
                   {"b.cpp", "#include \"a.hpp\"\nnamespace ulsp::cli {\n"
                             "int run() { return cache::dir(); }\n}\n"}});
    EXPECT_TRUE(has_edge(g, "b.cpp:ulsp::cli::run -calls[resolved]-> a.hpp:ulsp::cache::dir"));
}

TEST(Resolve, KotlinQualifiedReceiverDoesNotUseTheImportedShortName) {
    CodeGraph g;
    test::load(g, {{"src/acme/Shape.kt", "package acme\nclass Shape { fun area() = 1 }\n"},
                   {"src/other/Shape.kt", "package other\nclass Shape { fun area() = 2 }\n"},
                   {"src/app/App.kt", "package app\nimport other.Shape\n"
                                      "fun exact(x: acme.Shape) = x.area()\n"
                                      "fun short(x: Shape) = x.area()\n"
                                      "fun missing(x: absent.Shape) = x.area()\n"}});
    const auto edges = g.dump_edges();
    EXPECT_TRUE(
        has_edge(g, "src/app/App.kt:exact -calls[heuristic]-> src/acme/Shape.kt:Shape.area"))
        << ::testing::PrintToString(edges);
    EXPECT_TRUE(
        has_edge(g, "src/app/App.kt:short -calls[heuristic]-> src/other/Shape.kt:Shape.area"))
        << ::testing::PrintToString(edges);
    for (const auto& edge : edges) {
        if (edge.starts_with("src/app/App.kt:exact -calls")) {
            EXPECT_EQ(edge.find("src/other/Shape.kt"), std::string::npos) << edge;
        }
        EXPECT_FALSE(edge.starts_with("src/app/App.kt:missing -calls")) << edge;
    }

    // The selected class may disappear without any change to the file's
    // short definition names. Its callers must drop the edge and stay parked.
    test::feed(g, "src/acme/Shape.kt", "package moved\nclass Shape { fun area() = 1 }\n");
    g.settle();
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("src/app/App.kt:exact -calls")) << edge;
    }

    // An exact class without the member cannot borrow it from another Shape.
    test::feed(g, "src/acme/Shape.kt", "package acme\nclass Shape\n");
    g.settle();
    for (const auto& edge : g.dump_edges()) {
        EXPECT_FALSE(edge.starts_with("src/app/App.kt:exact -calls")) << edge;
    }
}

TEST(Resolve, KotlinQualifiedReceiversFindJavaDeclarations) {
    CodeGraph g;
    test::load(
        g,
        {{"src/main/java/acme/Base.java", "package acme; public class Base { "
                                          "public void inherited() {} }"},
         {"src/main/java/acme/Shape.java", "package acme; public class Shape extends Base { "
                                           "public void direct() {} }"},
         {"src/main/kotlin/other/Shape.kt", "package other\nclass Shape { fun inherited() {} }"},
         {"src/main/kotlin/app/Main.kt", "package app\nimport other.Shape\n"
                                         "fun use(x: acme.Shape) { x.direct(); x.inherited() }"}});
    EXPECT_TRUE(has_edge(g, "src/main/kotlin/app/Main.kt:use -calls[heuristic]-> "
                            "src/main/java/acme/Shape.java:Shape.direct"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "src/main/kotlin/app/Main.kt:use -calls[heuristic]-> "
                            "src/main/java/acme/Base.java:Base.inherited"))
        << test::reference_edges(g);
}

} // namespace
