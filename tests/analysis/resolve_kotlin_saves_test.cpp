// What a lambda of one Kotlin file runs on, another file says: the function it is given to, the
// alias that names its type, the class of the object. A save of any of those is news to the
// first, and so is an `expect` that comes or goes.
#include "one_save.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

const std::string kTypes = "package shop\n"
                           "class Box { fun put() {} }\n"
                           "class Desk { fun put() {} }\n";
const std::string kUse = "package shop\nfun use() = fill { put() }\n";
const std::string kWrites = "package shop\nfun use(till: Till) {\n    till.level = 2\n}\n";

const std::vector<test::Save> kSaves{
    {"TheFunctionRunsItOnAnother",
     {{"types.kt", kTypes},
      {"fill.kt", "package shop\nfun fill(block: Box.() -> Unit) {}\n"},
      {"use.kt", kUse}},
     {{"fill.kt", "package shop\nfun fill(block: Desk.() -> Unit) {}\n"}}},
    {"TheFunctionRunsItOnNothing",
     {{"types.kt", kTypes},
      {"fill.kt", "package shop\nfun fill(block: Box.() -> Unit) {}\n"},
      {"use.kt", kUse}},
     {{"fill.kt", "package shop\nfun fill(block: (Box) -> Unit) {}\n"}}},
    {"TheAliasNamesAnother",
     {{"types.kt", kTypes},
      {"alias.kt", "package shop\ntypealias Fill = Box.() -> Unit\n"},
      {"fill.kt", "package shop\nfun fill(block: Fill) {}\n"},
      {"use.kt", kUse}},
     {{"alias.kt", "package shop\ntypealias Fill = Desk.() -> Unit\n"}}},
    {"TheClassGetsTheMember",
     {{"types.kt", "package shop\nclass Box\n"},
      {"fill.kt", "package shop\nfun fill(block: Box.() -> Unit) {}\nfun put() {}\n"},
      {"use.kt", kUse}},
     {{"types.kt", kTypes}}},
    {"TheClassGetsTheBaseOfAnExtension",
     {{"types.kt", "package shop\nopen class Base\nclass Box\n"},
      {"fill.kt", "package shop\nfun fill(block: Box.() -> Unit) {}\nfun Base.put() {}\n"},
      {"use.kt", kUse}},
     {{"types.kt", "package shop\nopen class Base\nclass Box : Base()\n"}}},
    {"TheExtensionTurnsPrivate",
     {{"types.kt", "package shop\nclass Box\n"},
      {"fill.kt", "package shop\nfun fill(block: Box.() -> Unit) {}\nfun Box.put() {}\n"},
      {"use.kt", kUse}},
     {{"fill.kt", "package shop\nfun fill(block: Box.() -> Unit) {}\nprivate fun Box.put() {}\n"}}},
    {"TheImportedExtensionComes",
     {{"kb/V.kt", "package kb\n"},
      {"use/J.kt", "package use\nimport kb.setup\nfun Project.go() { setup() }\n"}},
     {{"kb/V.kt", "package kb\nfun Project.setup() {}\n"}}},
    {"TheImportedExtensionTakesAnotherType",
     {{"kb/V.kt", "package kb\nfun Project.setup() {}\n"},
      {"use/J.kt", "package use\nimport kb.setup\nfun Project.go() { setup() }\n"}},
     {{"kb/V.kt", "package kb\nfun Other.setup() {}\n"}}},
    {"TheVarTurnsIntoAVal",
     {{"conf.kt", "package shop\nvar limit = 1\n"},
      {"use.kt", "package shop\nfun use() { limit = 2 }\n"}},
     {{"conf.kt", "package shop\nval limit = 1\n"}}},
    {"TheValOfAClassTurnsIntoAVar",
     {{"till.kt", "package shop\nclass Till {\n    val level = 1\n}\n"}, {"use.kt", kWrites}},
     {{"till.kt", "package shop\nclass Till {\n    var level = 1\n}\n"}}},
    {"TheVarOfAClassTurnsIntoAVal",
     {{"till.kt", "package shop\nclass Till {\n    var level = 1\n}\n"}, {"use.kt", kWrites}},
     {{"till.kt", "package shop\nclass Till {\n    val level = 1\n}\n"}}},
    {"TheExpectComes",
     {{"net/common/src/P.kt", "package shop\n"},
      {"net/jvm/src/P.kt", "package shop\nactual fun proxy(url: String) {}\n"}},
     {{"net/common/src/P.kt", "package shop\nexpect fun proxy(url: String)\n"}}},
    {"TheExpectTakesAnotherType",
     {{"net/common/src/P.kt", "package shop\nexpect fun proxy(url: String)\n"},
      {"net/jvm/src/P.kt", "package shop\nactual fun proxy(url: String) {}\n"}},
     {{"net/common/src/P.kt", "package shop\nexpect fun proxy(url: Int)\n"}}},
    {"TheExpectGoes",
     {{"net/common/src/P.kt", "package shop\nexpect fun proxy(url: String)\n"},
      {"net/jvm/src/P.kt", "package shop\nactual fun proxy(url: String) {}\n"}},
     {{"net/common/src/P.kt", ""}}},
};

class KotlinSaves : public testing::TestWithParam<test::Save> {};

TEST_P(KotlinSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(KotlinSaves, LeaveWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

INSTANTIATE_TEST_SUITE_P(Saves, KotlinSaves, testing::ValuesIn(kSaves),
                         [](const auto& save) { return save.param.name; });

} // namespace
