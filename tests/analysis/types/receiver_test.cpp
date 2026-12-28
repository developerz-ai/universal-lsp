// Tier 3 receiver edges, golden projects and precision versus Tier 2.
#include "../project.hpp"
#include "scip.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::analysis;

bool updating() {
    const char* v = std::getenv(
        "ULSP_UPDATE_GOLDEN"); // NOLINT(concurrency-mt-unsafe): read once, before threads
    return v != nullptr && std::string_view(v) == "1";
}

fs::path project(std::string_view language) {
    return fs::path(ULSP_TYPES_PROJECTS) / language;
}

class TypedProject : public ::testing::TestWithParam<std::string> {};

TEST_P(TypedProject, ResolvesToTheGoldenEdges) {
    const auto dir = project(GetParam());
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, test::read_tree(dir));
    const auto actual = test::reference_edges(g);
    const auto golden = (dir / "_expected.edges").string();
    if (updating()) {
        std::ofstream(golden, std::ios::binary) << actual;
        return;
    }
    EXPECT_EQ(test::read_file(golden), actual)
        << GetParam()
        << ": resolved edges changed. If intended: `bin/dev golden`, review the diff.";
}

INSTANTIATE_TEST_SUITE_P(Languages, TypedProject,
                         ::testing::Values("typescript", "lua", "python", "go", "java", "rust",
                                           "ruby", "csharp", "kotlin", "php", "swift", "c"),
                         [](const auto& param_info) { return param_info.param; });

TEST(TypedReceivers, TypeScriptUpgradesCandidatesAndLosesNothing) {
    const auto p = test::measure(test::read_tree(project("typescript")));
    EXPECT_EQ(p.candidate_to_certain, 10U) << p.report();
    EXPECT_EQ(p.heuristic_to_resolved, 5U) << p.report();
    EXPECT_EQ(p.lost_certain, 0U) << p.report();
    EXPECT_GE(p.typed_receivers, 5U) << p.report();
}

TEST(TypedReceivers, DirectCallbackUsesTheKnownParameterAtItsPosition) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"app.ts", R"(class Item { run() {} } class Other { run() {} }
function visit(n: number, cb = (x: Item) => {}) {} function useDefault() { visit(1, (x) => x.run()); }
function check(n: number, cb: (x: Item) => void) {} function useTyped() { check(1, (x) => x.run()); }
function generic(cb: <T>(x: Item) => void) {} function useGeneric() { generic((x) => x.run()); }
function rest(cb: (x: Item, ...args: number[]) => void) {} function useRest() { rest((x) => x.run()); }
function optional(cb: (x?: Item) => void) {} function useOptional() { optional((x) => x.run()); }
function overload(cb: (x: Item) => void): void;
function overload(cb: (x: Other) => void): void;
function overload(cb: (x: Item) => void) {} function useOverload() { overload((x) => x.run()); }
function zero(cb: () => void) {} function useZero() { zero((x) => x.run()); }
function shifted(xs: any[]) { check(...xs, (x) => x.run()); } function beforeSpread(xs: any[]) { check(1, (x) => x.run(), ...xs); }
function unknown(check: any) { check(1, (x) => x.run()); })"}});
    const auto edges = test::reference_edges(g);
    for (const std::string use : {"useDefault", "useTyped", "useGeneric", "useRest", "useOptional",
                                  "useZero", "useOverload", "shifted", "beforeSpread", "unknown"}) {
        const auto from = "app.ts:" + use + " -calls[resolved]-> app.ts:";
        const bool known = use == "useDefault" || use == "useTyped" || use == "beforeSpread";
        EXPECT_EQ(edges.find(from + "Item.run") != std::string::npos, known) << use << edges;
        EXPECT_EQ(edges.find(from + "Other.run"), std::string::npos) << use << '\n' << edges;
    }
}

TEST(TypedReceivers, GoJavaAndRustGainCertainEdgesAndLoseNone) {
    // Cross-file chains upgrade candidates without losing any certain edges.
    for (const std::string language : {"go", "java", "rust"}) {
        const auto p = test::measure(test::read_tree(project(language)));
        std::cout << "[ gain ] types/projects/" << language << ": " << p.report() << '\n';
        EXPECT_GE(p.candidate_to_certain + p.unresolved_to_certain, 2U)
            << language << ": " << p.report();
        EXPECT_EQ(p.lost_certain, 0U) << language << ": " << p.report();
        EXPECT_GE(p.typed_receivers, 2U) << language << ": " << p.report();
    }
}

TEST(TypedReceivers, ATypeParameterNamedLikeARealClassTypesNoReceiver) {
    // The type parameter is not the real class spelled `T`.
    const auto certain_to = [](const std::map<std::string, std::string>& files,
                               std::string_view target) {
        graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
        test::load(g, files);
        const auto edges = test::reference_edges(g);
        std::string found;
        for (std::size_t at = 0; at < edges.size();) {
            const auto end = std::min(edges.find('\n', at), edges.size());
            const auto line = edges.substr(at, end - at);
            if (line.ends_with(target) && line.find("-calls[") != std::string::npos) {
                found += line + "\n";
            }
            at = end + 1;
        }
        return found;
    };
    EXPECT_EQ(
        certain_to(
            {{"src/shop/T.java", "package shop;\npublic class T { public void run() {} }\n"},
             {"src/shop/Shape.java",
              "package shop;\npublic class Shape { public void run() {} }\n"},
             {"src/shop/App.java",
              "package shop;\n"
              "class Box<T extends Shape> { T held; void use(T x) { x.run(); held.run(); } }\n"
              "class App {\n"
              "  <T extends Shape> void bounded(T x) { x.run(); }\n"
              "  <T> void free(T x) { x.run(); }\n"
              "}\n"}},
            "T.java:T.run"),
        "");
    EXPECT_EQ(certain_to({{"go.mod", "module example.com/shop\n\ngo 1.22\n"},
                          {"shop/t.go", "package shop\n\ntype T struct{}\n\nfunc (T) Run() {}\n"},
                          {"shop/other.go",
                           "package shop\n\ntype Other struct{}\n\nfunc (Other) Run() {}\n"},
                          {"shop/app.go", "package shop\n\ntype Runner interface{ Run() }\n"
                                          "type Box[T Runner] struct{ held T }\n"
                                          "func (b *Box[T]) Use(x T) { x.Run(); b.held.Run() }\n"
                                          "func Bounded[T Runner](x T) { x.Run() }\n"
                                          "func Two[K, T any](x T) { x.Run() }\n"}},
                         "t.go:T.Run"),
              "");
    EXPECT_EQ(
        certain_to({{"src/t.rs", "pub struct T {}\nimpl T { pub fn run(&self) {} }\n"},
                    {"src/other.rs", "pub struct Other {}\nimpl Other { pub fn run(&self) {} }\n"},
                    {"src/main.rs",
                     "mod other;\nmod t;\n"
                     "trait Shape { fn run(&self); }\n"
                     "struct Bx<T: Shape> { held: T }\n"
                     "impl<T> Bx<T> { fn use_it(&self, x: T) { x.run(); self.held.run(); } }\n"
                     "fn bounded<T: Shape>(x: T) { x.run(); }\n"
                     "fn free<T>(x: T) where T: Shape { x.run(); }\n"
                     "fn main() {}\n"}},
                   "t.rs:T::run"),
        "");
}

struct Truth {
    std::string language;
    /// Certain edges Tier 3 adds over Tier 2, every one SCIP-confirmed.
    std::size_t gained;
};

class ScipChecked : public ::testing::TestWithParam<Truth> {};

TEST_P(ScipChecked, EveryTier3EdgeIsConfirmedBySCIP) {
    // _scip.tsv: a compiler-backed indexer's reference -> definition pairs for
    // the project (scip-typescript, scip-java; scripts/fixtures/scip-truth.ts).
    // Every certain edge receiver typing adds is one the compiler agrees with,
    // and precision never drops.
    const auto& truth = GetParam();
    const auto dir = project(truth.language);
    const auto r =
        test::scip_measure(test::read_tree(dir), test::read_file((dir / "_scip.tsv").string()));
    std::cout << "[ scip ] types/projects/" << truth.language << ": " << r.report() << '\n';
    for (const auto& w : r.wrong) {
        ADD_FAILURE() << "not in SCIP: " << w;
    }
    EXPECT_EQ(r.gained_confirmed, r.gained) << r.report();
    EXPECT_EQ(r.gained, truth.gained) << r.report();
    EXPECT_GE(r.tier3.precision(), r.tier2.precision()) << r.report();
    EXPECT_GE(r.tier3.precision(), 0.95) << r.report();
    EXPECT_GT(r.tier3.recall(), r.tier2.recall()) << r.report();
}

INSTANTIATE_TEST_SUITE_P(Projects, ScipChecked,
                         ::testing::Values(Truth{"typescript", 10}, Truth{"java", 4}),
                         [](const auto& param_info) { return param_info.param.language; });

TEST(TypedReceivers, ScipTruthIsReadByTabsAndNeverScoresEmpty) {
    const auto row = test::parse_truth("src/my app.ts\t3\t4\tsrc/a b.ts\t1\t2");
    EXPECT_EQ(row.ref_path, "src/my app.ts");
    EXPECT_EQ(row.def_path, "src/a b.ts");
    EXPECT_EQ(row.def_col, 2U);
    EXPECT_THROW((void)test::parse_truth("src/a.ts 3 4 src/b.ts 1 2"), ulsp::core::InvariantError);
    const std::map<std::string, std::string> files{{"src/a.ts", "export function a() {}\n"}};
    EXPECT_THROW((void)test::scip_measure(files, ""), ulsp::core::InvariantError)
        << "no ground truth is unscored, never 100%";
}

TEST(TypedReceivers, RetargetingAnImportAlongAMemberPathReResolvesItsReaders) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    const std::string store = "export class Store {\n  get(): void {}\n}\n";
    test::load(
        g, {{"src/a.ts", store},
            {"src/b.ts", store},
            {"src/repo.ts", "import { Store } from \"./a\";\n"
                            "export class Repo {\n  find(): Store { return new Store(); }\n}\n"},
            {"src/app.ts", "import { Repo } from \"./repo\";\n"
                           "export function main(repo: Repo) {\n  repo.find().get();\n}\n"}});
    const auto to_a = "src/app.ts:main -calls[resolved]-> src/a.ts:Store.get";
    const auto to_b = "src/app.ts:main -calls[resolved]-> src/b.ts:Store.get";
    ASSERT_NE(test::reference_edges(g).find(to_a), std::string::npos) << test::reference_edges(g);
    test::feed(g, "src/repo.ts",
               "import { Store } from \"./b\";\n"
               "export class Repo {\n  find(): Store { return new Store(); }\n}\n");
    g.settle();
    const auto edges = test::reference_edges(g);
    EXPECT_EQ(edges.find(to_a), std::string::npos) << edges;
    EXPECT_NE(edges.find(to_b), std::string::npos) << edges;
}

TEST(TypedReceivers, AMemberPathStaysOnItsOwnClass) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(
        g, {{"src/store.ts", "export class Store {\n  get(): void {}\n}\n"
                             "export class Cache {\n  get(): void {}\n}\n"},
            {"src/base.ts", "import { Store } from \"./store\";\n"
                            "export class Base {\n  find(): Store { return new Store(); }\n}\n"},
            {"src/a.ts", "import { Base } from \"./base\";\nexport class Repo extends Base {}\n"},
            {"src/b.ts", "import { Cache } from \"./store\";\n"
                         "export class Repo {\n  find(): Cache { return new Cache(); }\n}\n"},
            {"src/app.ts", "import { Repo } from \"./a\";\n"
                           "export function main(repo: Repo) {\n  repo.find().get();\n}\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("src/app.ts:main -calls[resolved]-> src/base.ts:Base.find"),
              std::string::npos)
        << edges;
    EXPECT_EQ(edges.find("src/app.ts:main -calls[resolved]-> src/b.ts:Repo.find"),
              std::string::npos)
        << edges;
    EXPECT_NE(edges.find("src/app.ts:main -calls[resolved]-> src/store.ts:Store.get"),
              std::string::npos)
        << edges;
    EXPECT_EQ(edges.find("src/app.ts:main -calls[resolved]-> src/store.ts:Cache.get"),
              std::string::npos)
        << edges;
}

TEST(TypedReceivers, AQualifiedMemberPathIsFollowedThroughANamespaceImport) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(
        g, {{"src/store.ts", "export class Store { get(): void {} }\n"
                             "export class Cache { get(): void {} }\n"},
            {"src/base.ts", "import { Store } from \"./store\";\n"
                            "export class Base { find(): Store { return new Store(); } }\n"},
            {"src/a.ts", "import { Base } from \"./base\";\nexport class Repo extends Base {}\n"},
            {"src/b.ts", "import { Cache } from \"./store\";\n"
                         "export class Repo { find(): Cache { return new Cache(); } }\n"},
            {"src/app.ts", "import * as a from \"./a\";\n"
                           "export function main(repo: a.Repo) { repo.find().get(); }\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_NE(edges.find("src/app.ts:main -calls[resolved]-> src/base.ts:Base.find"),
              std::string::npos)
        << edges;
    EXPECT_NE(edges.find("src/app.ts:main -calls[resolved]-> src/store.ts:Store.get"),
              std::string::npos)
        << edges;
    EXPECT_EQ(edges.find("-> src/store.ts:Cache.get"), std::string::npos) << edges;
}

TEST(TypedReceivers, RemovingTheBaseImportCutsACertainForeignMemberPath) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(
        g, {{"src/store.ts", "export class Store { get(): void {} }\n"
                             "export class Cache { get(): void {} }\n"},
            {"src/base.ts", "import { Store } from \"./store\";\n"
                            "export class Base { find(): Store { return new Store(); } }\n"},
            {"src/a.ts", "import { Base } from \"./base\";\nexport class Repo extends Base {}\n"},
            {"src/b.ts", "import { Cache } from \"./store\";\n"
                         "export class Repo { find(): Cache { return new Cache(); } }\n"},
            {"src/app.ts", "import { Repo } from \"./a\";\n"
                           "export function main(repo: Repo) { repo.find().get(); }\n"}});
    const auto before = test::reference_edges(g);
    ASSERT_NE(before.find("src/app.ts:main -calls[resolved]-> src/store.ts:Store.get"),
              std::string::npos)
        << before;

    test::feed(g, "src/a.ts", "export class Repo extends Base {}\n");
    g.settle();
    const auto after = test::reference_edges(g);
    EXPECT_EQ(after.find("src/app.ts:main -calls[resolved]"), std::string::npos) << after;
    EXPECT_NE(
        after.find("src/app.ts:main -calls_candidate[heuristic of 2]-> src/store.ts:Store.get"),
        std::string::npos)
        << after;
    EXPECT_NE(
        after.find("src/app.ts:main -calls_candidate[heuristic of 2]-> src/store.ts:Cache.get"),
        std::string::npos)
        << after;
}

TEST(TypedReceivers, AQualifiedPythonBaseUsesItsImportedModule) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    const auto repo = [](std::string_view base) {
        return "import base\nfrom base import Base\nimport unrelated as providers\nclass Repo(" +
               std::string(base) + "): pass\n";
    };
    test::load(g, {{"base.py", "class Base:\n    def find(self) -> None: pass\n"},
                   {"unrelated.py", "class Base:\n    def find(self) -> None: pass\n"},
                   {"repo.py", repo("Base")},
                   {"app.py", "from repo import Repo\ndef use(repo: Repo):\n    repo.find()\n"}});
    const auto before = test::reference_edges(g);
    ASSERT_NE(before.find("app.py:use -calls[resolved]-> base.py:Base.find"), std::string::npos)
        << before;

    test::feed(g, "repo.py", repo("base.Base"));
    g.settle();
    EXPECT_NE(test::reference_edges(g).find("app.py:use -calls[resolved]-> base.py:Base.find"),
              std::string::npos)
        << test::reference_edges(g);

    test::feed(g, "repo.py", repo("providers.Base"));
    g.settle();
    const auto after = test::reference_edges(g);
    EXPECT_EQ(after.find("app.py:use -calls[resolved]-> base.py:Base.find"), std::string::npos)
        << after;
    EXPECT_NE(after.find("app.py:use -calls[resolved]-> unrelated.py:Base.find"), std::string::npos)
        << after;
}

TEST(TypedReceivers, ChangingABaseReResolvesPathsThroughIt) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(
        g,
        {{"src/store.ts", "export class Store {\n  get(): void {}\n}\n"
                          "export class Cache {\n  get(): void {}\n}\n"},
         {"src/bases.ts", "import { Cache, Store } from \"./store\";\n"
                          "export class A {\n  top(): Store { return new Store(); }\n}\n"
                          "export class B {\n  top(): Cache { return new Cache(); }\n}\n"},
         {"src/shelf.ts", "import { A, B } from \"./bases\";\nexport class Shelf extends A {}\n"},
         {"src/app.ts", "import { Shelf } from \"./shelf\";\n"
                        "export function main(s: Shelf) {\n  s.top().get();\n}\n"}});
    ASSERT_NE(
        test::reference_edges(g).find("src/app.ts:main -calls[resolved]-> src/store.ts:Store.get"),
        std::string::npos)
        << test::reference_edges(g);
    test::feed(g, "src/shelf.ts",
               "import { A, B } from \"./bases\";\nexport class Shelf extends B {}\n");
    g.settle();
    const auto edges = test::reference_edges(g);
    EXPECT_EQ(edges.find("src/app.ts:main -calls[resolved]-> src/store.ts:Store.get"),
              std::string::npos)
        << edges;
    EXPECT_NE(edges.find("src/app.ts:main -calls[resolved]-> src/store.ts:Cache.get"),
              std::string::npos)
        << edges;
}

TEST(TypedReceivers, ReorderingPythonBasesReResolvesTheirMembers) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"base.py", "class A:\n    def run(self) -> None: pass\n"
                               "class B:\n    def run(self) -> None: pass\n"},
                   {"shelf.py", "from base import A, B\nclass Shelf(A, B): pass\n"},
                   {"app.py", "from shelf import Shelf\n"
                              "def use(x: Shelf) -> None:\n    x.run()\n"}});
    const auto before = test::reference_edges(g);
    ASSERT_NE(before.find("app.py:use -calls[resolved]-> base.py:A.run"), std::string::npos)
        << before;
    test::feed(g, "shelf.py", "from base import A, B\nclass Shelf(B, A): pass\n");
    g.settle();
    const auto after = test::reference_edges(g);
    EXPECT_NE(after.find("app.py:use -calls[resolved]-> base.py:B.run"), std::string::npos)
        << after;
    EXPECT_EQ(after.find("app.py:use -calls[resolved]-> base.py:A.run"), std::string::npos)
        << after;
}

TEST(TypedReceivers, AnImportedPythonConstructorUsesItsNewResult) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"base.py", "class Other:\n    def run(self): pass\n"
                               "class C:\n    def __new__(cls) -> Other: return Other()\n"
                               "    def run(self): pass\n"},
                   {"app.py", "from base import C\ndef use():\n    C().run()\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_EQ(edges.find("app.py:use -calls[resolved]-> base.py:C.run"), std::string::npos)
        << edges;
    EXPECT_NE(edges.find("app.py:use -calls[resolved]-> base.py:Other.run"), std::string::npos)
        << edges;

    test::feed(g, "base.py",
               "class Other:\n    def run(self): pass\n"
               "class C:\n    def run(self): pass\n");
    g.settle();
    const auto changed = test::reference_edges(g);
    EXPECT_NE(changed.find("app.py:use -calls[resolved]-> base.py:C.run"), std::string::npos)
        << changed;
    EXPECT_EQ(changed.find("app.py:use -calls[resolved]-> base.py:Other.run"), std::string::npos)
        << changed;
}

TEST(TypedReceivers, ADepthFirstPythonDiamondIsNotACertainMember) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"base.py", "class O:\n    def run(self) -> None: pass\n"
                               "class A(O): pass\n"
                               "class B(O):\n    def run(self) -> None: pass\n"
                               "class Shelf(A, B): pass\n"},
                   {"app.py", "from base import Shelf\ndef use(x: Shelf):\n    x.run()\n"}});
    EXPECT_EQ(test::reference_edges(g).find("app.py:use -calls[resolved]-> base.py:O.run"),
              std::string::npos)
        << test::reference_edges(g);
}

TEST(TypedReceivers, SuperDoesNotUseDepthFirstOrderInAPythonDiamond) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"diamond.py", "class A:\n    def run(self): pass\n"
                                  "class B(A): pass\n"
                                  "class D(A):\n    def run(self): pass\n"
                                  "class C(B, D):\n    def test(self): super().run()\n"
                                  "class S(A):\n    def test(self): super().run()\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_EQ(edges.find("diamond.py:C.test -calls[resolved]-> diamond.py:A.run"),
              std::string::npos)
        << edges;
    EXPECT_NE(edges.find("diamond.py:C.test -calls[resolved]-> diamond.py:D.run"),
              std::string::npos)
        << edges;
    EXPECT_NE(edges.find("diamond.py:S.test -calls[resolved]-> diamond.py:A.run"),
              std::string::npos)
        << edges;
}

TEST(TypedReceivers, AnUnresolvedEarlierAncestorDoesNotProveALaterBaseMember) {
    graph::CodeGraph g(ulsp::analysis::parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"shelf.py", "class First(Missing): pass\n"
                                "class Second:\n    def run(self) -> None: pass\n"
                                "class Shelf(First, Second): pass\n"},
                   {"app.py", "from shelf import Shelf\ndef use(x: Shelf):\n    x.run()\n"}});
    const auto edges = test::reference_edges(g);
    EXPECT_EQ(edges.find("app.py:use -calls[resolved]-> shelf.py:Second.run"), std::string::npos)
        << edges;
}

TEST(TypedReceivers, TheResolveFixturesGainAndLoseNothing) {
    for (const auto* language : {"typescript", "lua"}) {
        const auto dir = fs::path(ULSP_ANALYSIS_FIXTURES) / language / "resolve";
        const auto p = test::measure(test::read_tree(dir));
        EXPECT_EQ(p.lost_certain, 0U) << language << ": " << p.report();
        std::cout << "[ precision ] fixtures/" << language << "/resolve: " << p.report() << '\n';
    }
}

TEST(TypedReceivers, PythonAnnotationsUpgradeCandidatesAndLoseNothing) {
    const auto p = test::measure(test::read_tree(project("python")));
    // repo.find(..).get (find's declared type, another file) and
    // maybe.get (Optional) upgrade main -> Store.get from a candidate pair;
    // main -> Store.put (fresh.put) and main -> Repo.find (repo.find) are
    // `resolved`, not a lexical guess. The untyped `something.get` stays a
    // candidate pair.
    EXPECT_EQ(p.candidate_to_certain, 1U) << p.report();
    EXPECT_EQ(p.heuristic_to_resolved, 2U) << p.report();
    EXPECT_GE(p.typed_receivers, 4U) << p.report();
    EXPECT_EQ(p.lost_certain, 0U) << p.report();
    std::cout << "[ precision ] types/projects/python: " << p.report() << '\n';
}

TEST(TypedReceivers, LuaMetatableClassesResolveTheirMethods) {
    const auto p = test::measure(test::read_tree(project("lua")));
    EXPECT_EQ(p.candidate_to_certain, 2U) << p.report();
    EXPECT_EQ(p.lost_certain, 0U) << p.report();
}

TEST(TypedReceivers, QualifiedPythonConstructorsAndReturnTypesKeepTheirOwner) {
    // FastAPI's routing.APIRouter receiver, with additional same-leaf classes.
    const std::string models = "class Outer:\n    class APIRouter:\n        def get(self): pass\n"
                               "class Other:\n    class APIRouter:\n        def get(self): pass\n"
                               "class APIRouter:\n    def get(self): pass\n";
    const std::string app = "from facade import Router\n"
                            "def make() -> Router.APIRouter: ...\n"
                            "def direct(): Router.APIRouter().get()\n"
                            "def chained(): make().get()\n"
                            "def unknown(Router): Router.APIRouter().get()\n";
    const std::string first_alias = "from models import Outer as Router\n";
    const std::string next_alias = "from models import Other as Router\n";
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"models.py", models}, {"facade.py", first_alias}, {"app.py", app}});
    const auto expect_owner = [](const std::string& edges, const std::string& owner) {
        for (const std::string use : {"direct", "chained"}) {
            EXPECT_NE(edges.find("app.py:" + use + " -calls[resolved]-> models.py:" + owner +
                                 ".APIRouter.get"),
                      std::string::npos)
                << edges;
        }
        EXPECT_EQ(edges.find("app.py:unknown -calls[resolved]"), std::string::npos) << edges;
    };
    expect_owner(test::reference_edges(g), "Outer");
    test::feed(g, "facade.py", next_alias);
    g.settle();
    const auto changed = test::reference_edges(g);
    expect_owner(changed, "Other");
    EXPECT_EQ(changed.find(" -calls[resolved]-> models.py:Outer.APIRouter.get"), std::string::npos)
        << changed;
    graph::CodeGraph fresh(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(fresh, {{"models.py", models}, {"facade.py", next_alias}, {"app.py", app}});
    EXPECT_EQ(changed, test::reference_edges(fresh));
}

} // namespace
