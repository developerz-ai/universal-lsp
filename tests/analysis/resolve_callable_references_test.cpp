// Kotlin's `::helper` names a function as `helper()` in its place calls it: the file's, the
// class's own, an imported one. What `x::helper` is depends on x.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class CallableReferences : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(CallableReferences, NameWhatACallWould) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kHelper = "package p\nfun helper(x: Int): Int = x\n"
                            "class Store(val n: Int) { fun grow(x: Int): Int = x }\n";
const std::string kOther = "package q\nclass Other {\n    fun helper(x: Int): Int = x\n"
                           "    fun grow(x: Int): Int = x\n}\n";

EdgeCase kotlin(const char* what, const std::string& run, const std::string& to,
                const std::string& expected, const std::string& from = "run") {
    return {what,
            {{"p/a.kt", kHelper}, {"q/other.kt", kOther}, {"r/use.kt", run}},
            "r/use.kt:" + from,
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Kotlin, CallableReferences,
    ::testing::Values(
        kotlin("imported", "package r\nimport p.helper\nfun run() = listOf(1).map(::helper)\n",
               "p/a.kt:helper", "certain"),
        kotlin("of the same package", "package p\nfun run() = listOf(1).map(::helper)\n",
               "p/a.kt:helper", "certain"),
        kotlin("returned", "package p\nfun run(): (Int) -> Int {\n    return ::helper\n}\n",
               "p/a.kt:helper", "certain"),
        kotlin("a constructor", "package p\nfun run() = listOf(1).map(::Store)\n", "p/a.kt:Store",
               "certain"),
        kotlin("the class's own method",
               "package r\nclass Use {\n    fun mine(x: Int): Int = x\n"
               "    fun run() = listOf(1).map(::mine)\n}\n",
               "r/use.kt:Use.mine", "certain", "Use.run"),
        kotlin("a method of the name is not meant",
               "package p\nfun run() = listOf(1).map(::helper)\n", "q/other.kt:Other.helper",
               "none"),
        kotlin("on a value of no known type",
               "package r\nfun run() {\n    val x = pick()\n    listOf(1).map(x::grow)\n}\n",
               "p/a.kt:Store.grow", "candidate")));

} // namespace
