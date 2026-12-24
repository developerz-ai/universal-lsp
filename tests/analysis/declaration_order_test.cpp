// In Java, C#, Kotlin, Swift, Go, Rust, PHP, TypeScript and JavaScript the members of a class,
// and the declarations of a file, may stand in any order: a program written in the opposite one
// has the same edges, by name. Held over every fixture of these languages, so a rule that asks
// what was declared before is found by whatever program a test of something else brings.
//
// Not covered: the overloads of TypeScript, which stand together (reversed.hpp), and the
// languages where the order means something (C, C++, Python, Ruby, Lua, Elixir).
#include "project.hpp"
#include "reversed.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <map>
#include <ostream>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;

struct Program {
    std::string name;
    Files files;
};

void PrintTo(const Program& p, std::ostream* out) {
    *out << p.name;
}

bool has_error(const parse::Language& language, const std::string& text) {
    return ts_node_has_error(ts_tree_root_node(test::parsed(language, text).get()));
}

/// `files` with each source in the opposite order, and how many are another text then.
std::pair<Files, int> backwards(const Files& files) {
    Files out = files;
    int moved = 0;
    for (auto& [path, text] : out) {
        const auto* language =
            resolve::Resolver::is_config(path) ? nullptr : test::detect(path, text);
        if (language == nullptr || test::movable(language->id()) == nullptr) {
            continue;
        }
        auto other = test::reversed(*language, text);
        EXPECT_EQ(has_error(*language, other), has_error(*language, text)) << path << '\n' << other;
        moved += other != text ? 1 : 0;
        text = std::move(other);
    }
    return {std::move(out), moved};
}

std::vector<std::string> sorted_edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin(), test::kFixtureRoot};
    test::load(g, files);
    auto edges = g.dump_edges();
    std::ranges::sort(edges);
    return edges;
}

/// PINNED: a member of a value whose class stands below is asked for before that class is read,
/// and a call's result does not wait for it (docs/analysis/known-limits.md). Where it is proven
/// in one order it is a guess in the other, never another edge. By program, those edges.
const std::map<std::string, std::set<std::string>>& known() {
    static const std::map<std::string, std::set<std::string>> edges{
        {"typescript_types_shapes",
         {"shapes.ts -calls[resolved]-> shapes.ts:Circle.save",
          "shapes.ts -calls_candidate[heuristic of 1]-> shapes.ts:Circle.save",
          "shapes.ts:run -calls[resolved]-> shapes.ts:Base.area",
          "shapes.ts:run -calls_candidate[heuristic of 1]-> shapes.ts:Base.area"}},
        {"javascript_types_shapes",
         {"shapes.js:run -calls[resolved]-> shapes.js:Base.area",
          "shapes.js:run -calls_candidate[heuristic of 1]-> shapes.js:Base.area"}},
        {"rust_plugin_main",
         {"main.rs:show_user -reads[resolved]-> main.rs:User::name",
          "main.rs:show_user -reads_candidate[heuristic of 1]-> main.rs:User::name"}}};
    return edges;
}

void expect_same_backwards(const Program& program) {
    SCOPED_TRACE(program.name);
    const auto [other, moved] = backwards(program.files);
    EXPECT_GT(moved, 0) << "nothing of it changed places";
    std::vector<std::string> differ;
    std::ranges::set_symmetric_difference(sorted_edges(program.files), sorted_edges(other),
                                          std::back_inserter(differ));
    const auto pinned = known().find(program.name);
    EXPECT_EQ(std::set<std::string>(differ.begin(), differ.end()),
              pinned == known().end() ? std::set<std::string>{} : pinned->second);
}

/// Every project and lone file of `language` among the fixtures that is another text backwards.
std::vector<Program> fixtures(const std::string& language) {
    namespace fs = std::filesystem;
    const fs::path tests{ULSP_ANALYSIS_TESTS};
    const fs::path plugins{ULSP_PLUGIN_SAMPLES};
    std::vector<Program> out;
    const auto lone = [&](const std::string& name, const fs::path& dir) {
        for (const auto& [path, text] : test::read_tree(dir)) {
            const auto* found =
                path.find('/') == std::string::npos ? test::detect(path, text) : nullptr;
            if (found != nullptr && found->id() == language &&
                test::reversed(*found, text) != text) {
                out.push_back({language + name + path.substr(0, path.find('.')), {{path, text}}});
            }
        }
    };
    for (const auto& [name, dir] :
         {std::pair{"_resolve", tests / "fixtures" / language / "resolve"},
          std::pair{"_project", tests / "types" / "projects" / language}}) {
        if (fs::exists(dir)) {
            out.push_back({language + name, test::read_tree(dir)});
        }
    }
    lone("_facts_", tests / "fixtures" / language);
    lone("_types_", tests / "types" / "fixtures" / language);
    if (fs::exists(plugins / language)) {
        lone("_plugin_", plugins / language);
    }
    lone("_kinds_", plugins / "kinds");
    return out;
}

const std::string kLanguages[] = {"java", "csharp", "kotlin",     "swift", "go",
                                  "rust", "php",    "typescript", "tsx",   "javascript"};

class DeclarationOrderOfFixtures : public ::testing::TestWithParam<std::string> {};

TEST_P(DeclarationOrderOfFixtures, LeavesTheEdges) {
    const auto programs = fixtures(GetParam());
    EXPECT_GE(programs.size(), 3U) << "a fixture directory that moved is not read";
    for (const auto& program : programs) {
        expect_same_backwards(program);
    }
}

INSTANTIATE_TEST_SUITE_P(Languages, DeclarationOrderOfFixtures, ::testing::ValuesIn(kLanguages),
                         [](const auto& language) { return language.param; });

class DeclarationOrder : public ::testing::TestWithParam<Program> {};

TEST_P(DeclarationOrder, LeavesTheEdges) {
    expect_same_backwards(GetParam());
}

/// A class that has a type of its own by a name the file around it has too, in the uses a type
/// has: a parameter, a field, what a method returns, a call's result, in a class beside it.
INSTANTIATE_TEST_SUITE_P(
    OwnTypes, DeclarationOrder,
    ::testing::Values(
        Program{"java",
                {{"Kit.java", "class Kit { int size() { return 1; } Kit more() { return this; } }\n"
                              "enum Kind { A; int rank() { return 1; } }\n"
                              "interface Shape { int area(); }\n"},
                 {"Spec.java",
                  "class Spec {\n"
                  "  static class Kit { int size() { return 2; } Kit more() { return this; } }\n"
                  "  enum Kind { B; int rank() { return 2; } }\n"
                  "  interface Shape { int area(); }\n"
                  "  record Pair(Kit left) { int both() { return left.size(); } }\n"
                  "  private final Kit held = new Kit();\n"
                  "  private Spec(Kit k) { k.size(); }\n"
                  "  int given(Kit k) { return k.size(); }\n"
                  "  int field() { return held.size(); }\n"
                  "  static Kit make() { return new Kit(); }\n"
                  "  int chain() { return make().more().size(); }\n"
                  "  int local() { Kit k = make(); return k.size(); }\n"
                  "  int kind(Kind k) { return k.rank(); }\n"
                  "  int shape(Shape s) { return s.area(); }\n"
                  "  int all(java.util.List<Kit> ks) { for (Kit k : ks) k.size(); return 0; }\n"
                  "  class Inner { int run(Kit k) { return k.size() + held.size(); } }\n}\n"},
                 {"Use.java", "class Use { int run() { return Spec.make().more().size(); }\n"
                              "  int kit(Kit k) { return k.size(); } }\n"}}},
        Program{"csharp",
                {{"Kit.cs", "class Kit { public int Size() { return 1; } }\n"
                            "interface IShape { int Area(); }\n"},
                 {"Spec.cs", "class Spec {\n"
                             "  public class Kit { public int Size() { return 2; }\n"
                             "    public Kit More() { return this; } }\n"
                             "  public interface IShape { int Area(); }\n"
                             "  private readonly Kit held = new Kit();\n"
                             "  public Kit Own { get; set; }\n"
                             "  Spec(Kit k) { k.Size(); }\n"
                             "  int Given(Kit k) { return k.Size(); }\n"
                             "  int Field() { return held.Size() + Own.Size(); }\n"
                             "  public static Kit Make() { return new Kit(); }\n"
                             "  int Chain() { return Make().More().Size(); }\n"
                             "  int Local() { var k = Make(); return k.Size(); }\n"
                             "  int Shape(IShape s) { return s.Area(); }\n"
                             "  class Inner { int Run(Kit k) { return k.Size(); } }\n}\n"},
                 {"Use.cs", "class Use { int Run() { return Spec.Make().More().Size(); }\n"
                            "  int Take(Kit k) { return k.Size(); } }\n"}}},
        Program{"kotlin",
                {{"Kit.kt", "class Kit { fun size(): Int { return 1 } }\n"
                            "interface Shape { fun area(): Int }\n"},
                 {"Spec.kt", "class Spec(val first: Kit) {\n"
                             "  class Kit { fun size(): Int { return 2 }\n"
                             "    fun more(): Kit { return this } }\n"
                             "  interface Shape { fun area(): Int }\n"
                             "  private val held: Kit = Kit()\n"
                             "  constructor(k: Kit, n: Int) : this(k) { k.size() }\n"
                             "  fun given(k: Kit): Int { return k.size() }\n"
                             "  fun field(): Int { return held.size() + first.size() }\n"
                             "  fun make(): Kit { return Kit() }\n"
                             "  fun chain(): Int { return make().more().size() }\n"
                             "  fun local(): Int { val k = make(); return k.size() }\n"
                             "  fun shape(s: Shape): Int { return s.area() }\n"
                             "  class Inner { fun run(k: Kit): Int { return k.size() } }\n}\n"},
                 {"Use.kt", "class Use { fun run(s: Spec): Int { return s.make().more().size() }\n"
                            "  fun take(k: Kit): Int { return k.size() } }\n"}}},
        Program{
            "swift",
            {{"Kit.swift", "class Kit { func size() -> Int { return 1 } }\n"
                           "protocol Shape { func area() -> Int }\n"},
             {"Spec.swift", "class Spec {\n"
                            "  class Kit { func size() -> Int { return 2 }\n"
                            "    func more() -> Kit { return self } }\n"
                            "  enum Kind { case b\n    func rank() -> Int { return 2 } }\n"
                            "  let held: Kit = Kit()\n"
                            "  init(k: Kit) { k.size() }\n"
                            "  func given(k: Kit) -> Int { return k.size() }\n"
                            "  func field() -> Int { return held.size() }\n"
                            "  func make() -> Kit { return Kit() }\n"
                            "  func chain() -> Int { return make().more().size() }\n"
                            "  func local() -> Int { let k = make(); return k.size() }\n"
                            "  func kind(k: Kind) -> Int { return k.rank() }\n"
                            "  class Inner { func run(k: Kit) -> Int { return k.size() } }\n}\n"},
             {"Use.swift",
              "class Use { func run(s: Spec) -> Int { return s.make().more().size() }\n"
              "  func take(k: Kit) -> Int { return k.size() } }\n"}}}),
    [](const auto& program) { return program.param.name; });

// What an extension adds is no superclass, wherever it stands.
INSTANTIATE_TEST_SUITE_P(Extensions, DeclarationOrder,
                         ::testing::Values(Program{
                             "swift_super",
                             {{"Square.swift",
                               "class Base { init(ratio: Double) {} }\n"
                               "class Square: Base { init() { super.init(ratio: 1) } }\n"
                               "extension Square: Comparable {}\n"
                               "protocol Shape { init(side: Double) }\n"}}}),
                         [](const auto& program) { return program.param.name; });

} // namespace
