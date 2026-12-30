// Two classes of one name, each in a file of its own: what a method of one calls by the bare name
// is no method of the other. Where a class is written in several files, it is one.
#include "edge_cases.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

/// `go` of class Till calls `open(1)`, which it does not have; `other` is a file with one that has.
EdgeCase bare(const char* what, const std::string& ext, const std::string& own,
              const std::string& other, const std::string& from, const char* to = "Till.open") {
    return {what,
            {{"t/a" + ext, own}, {"u/b" + ext, other}},
            "t/a" + ext + ":" + from,
            "u/b" + ext + ":" + to,
            "certain"};
}

class Namesakes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Namesakes, HaveMethodsOfTheirOwn) {
    EXPECT_NE(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

INSTANTIATE_TEST_SUITE_P(
    OfTwoClasses, Namesakes,
    ::testing::Values(
        bare("Dart", ".dart", "class Till extends Far { void go() { open(1); } }\n",
             "class Till extends Far { void open(int n) {} }\n", "Till"),
        bare("Scala", ".scala",
             "package t\nclass Till extends Far { def go(): Unit = { open(1) } }\n",
             "package t\nclass Till extends Far { def open(n: Int): Unit = {} }\n", "Till.go"),
        bare("C#", ".cs", "class Till : Far { void Go() { Open(1); } }\n",
             "class Till : Far { public void Open(int n) {} }\n", "Till.Go", "Till.Open"),
        bare("Swift", ".swift", "class Till: Far { func go() { open(1) } }\n",
             "class Till: Far { func open(_ n: Int) {} }\n", "Till.go"),
        bare("Kotlin", ".kt", "class Till : Far() { fun go() { open(1) } }\n",
             "class Till : Far() { fun open(n: Int) {} }\n", "Till.go"),
        bare("Java", ".java", "class Till extends Far { void go() { open(1); } }\n",
             "class Till extends Far { void open(int n) {} }\n", "Till.go"),
        bare("a type in one", ".java", "class Till extends Far { void go() { new Kit(); } }\n",
             "class Till extends Far { static class Kit {} }\n", "Till.go", "Till.Kit")));

class PartsOfAClass : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PartsOfAClass, HaveTheMethodsOfEachOther) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

INSTANTIATE_TEST_SUITE_P(
    InTwoFiles, PartsOfAClass,
    ::testing::Values(bare("Ruby", ".rb", "class Till < Far\n  def go\n    open(1)\n  end\nend\n",
                           "class Till\n  def open(n)\n  end\nend\n", "Till::go", "Till::open"),
                      bare("C#", ".cs", "partial class Till : Far { void Go() { Open(1); } }\n",
                           "partial class Till { public void Open(int n) {} }\n", "Till.Go",
                           "Till.Open"),
                      bare("Swift", ".swift", "class Till: Far { func go() { open(1) } }\n",
                           "extension Till { func open(_ n: Int) {} }\n", "Till.go")));

} // namespace
