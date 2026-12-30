// The files of a project come in any order: a new one is the last of all, a saved one the last of
// those that have its names. A graph says the same whichever came first, and each file waits for
// the same names: what a file waits for is what was asked on the way to its answers, so a loop that
// leaves at the first of several goes by what they are and not by who came first (in_own_order).
#include "fresh_graph.hpp"
#include "joined_projects.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <ostream>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
namespace fs = std::filesystem;

struct Program {
    std::string name;
    test::Project files;
};

void PrintTo(const Program& program, std::ostream* out) {
    *out << program.name;
}

/// What two graphs of `files` say of them that differ in the order alone; empty when nothing.
std::string differs_backwards(const test::Project& files) {
    test::ExtractedFiles extracted;
    graph::CodeGraph forth{parse::LanguageRegistry::builtin()};
    test::load(forth, files, extracted);
    graph::CodeGraph back{parse::LanguageRegistry::builtin()};
    test::load_backwards(back, files, extracted);
    const auto one = test::answers(forth, files, {});
    const auto other = test::answers(back, files, {});
    const auto waits = test::waits(forth, files);
    const auto others = test::waits(back, files);
    constexpr const char* first = "  the first path first ";
    constexpr const char* last = "  the last path first  ";
    return test::only_in(one.edges, other.edges, first) +
           test::only_in(other.edges, one.edges, last) +
           test::only_in(one.lines, other.lines, first) +
           test::only_in(other.lines, one.lines, last) + test::only_in(waits, others, first) +
           test::only_in(others, waits, last);
}

class LoadOrder : public testing::TestWithParam<Program> {};

TEST_P(LoadOrder, DecidesNothing) {
    EXPECT_EQ(differs_backwards(GetParam().files), "");
}

const std::string kSwiftPart = "extension Till {\n  func open(_ n: Int) {}\n}\n";

INSTANTIATE_TEST_SUITE_P(
    Programs, LoadOrder,
    testing::Values(
        // What two parts of a class have alike is one method, that of the first.
        Program{"SwiftAMethodInTwoParts",
                {{"a.swift", kSwiftPart},
                 {"b.swift", kSwiftPart},
                 {"till.swift", "class Till {\n  func open(_ name: String) {}\n}\n"},
                 {"use.swift", "func go() { Till().open(1) }\n"}}},
        // An extension of another type makes it a guess: of which one is no matter.
        Program{"KotlinTwoExtensionsOfOtherTypes",
                {{"a.kt", "class One\nfun One.shut() {}\n"},
                 {"b.kt", "fun shut(n: Int = 1) {}\n"},
                 {"c.kt", "class Two\nfun Two.shut() {}\n"},
                 {"use.kt", "class Use { fun go() { shut() } }\n"}}},
        // Which module the class extends is not read: one that is called so may have a `new`.
        Program{"RubyTwoModulesThatMayMakeIt",
                {{"a.rb", "module Shop\n  module Maker\n    include One\n  end\nend\n"},
                 {"b.rb", "module Maker\n  def new\n  end\nend\n"},
                 {"one.rb", "module One\nend\n"},
                 {"till.rb", "class Till\n  extend Maker\n  def tally\n  end\nend\n"},
                 {"use.rb", "def go\n  till = Till.new\n  till.tally\nend\n"}}}),
    [](const auto& program) { return program.param.name; });

INSTANTIATE_TEST_SUITE_P(Joined, LoadOrder,
                         testing::Values(Program{"frameworks", test::kFrameworks},
                                         Program{"autoloads", test::kAutoloads},
                                         Program{"modules", test::kModules},
                                         Program{"confined", test::kConfined},
                                         Program{"shared_packages", test::kSharedPackages},
                                         Program{"shown", test::kShown},
                                         Program{"type_places", test::kTypePlaces},
                                         Program{"lua_modules", test::kLuaModules},
                                         Program{"strangers", test::kStrangers}),
                         [](const auto& program) { return program.param.name; });

/// The projects of a language that the golden suites read, whatever they were written for.
class LoadOrderOfFixtures : public testing::TestWithParam<std::string> {};

TEST_P(LoadOrderOfFixtures, DecidesNothing) {
    const fs::path tests{ULSP_ANALYSIS_TESTS};
    int read = 0;
    for (const auto& dir :
         {tests / "fixtures" / GetParam() / "resolve", tests / "types" / "projects" / GetParam()}) {
        if (fs::exists(dir)) {
            ++read;
            EXPECT_EQ(differs_backwards(test::read_tree(dir)), "") << dir;
        }
    }
    EXPECT_GT(read, 0) << "a fixture directory that moved is not read";
}

INSTANTIATE_TEST_SUITE_P(Languages, LoadOrderOfFixtures,
                         testing::Values("c", "cpp", "csharp", "elixir", "go", "java", "javascript",
                                         "kotlin", "lua", "php", "python", "ruby", "rust", "swift",
                                         "typescript"),
                         [](const auto& language) { return language.param; });

} // namespace
