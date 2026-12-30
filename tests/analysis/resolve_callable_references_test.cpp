// Kotlin's `::helper` names a function as `helper()` in its place calls it: the file's, the
// class's own, an imported one. What `x::helper` is depends on x. Java's `x::helper` is a method,
// whatever field is called so.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class CallableReferences : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(CallableReferences, NameWhatACallWould) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// Of each reference to `size`: whether a `::` stands before it.
std::string colons_before_size(const std::string& language, const std::string& source) {
    const auto facts = test::extract(language, source);
    std::string out;
    for (std::uint32_t row = 0; row < facts.refs.size(); ++row) {
        if (facts.str(facts.refs.name[row]) == "size") {
            out += facts.refs.behind_colons(row) ? "::" : ".";
        }
    }
    return out;
}

TEST(ColonsBeforeAName, AreToldOfJavaAndKotlin) {
    EXPECT_EQ(colons_before_size("java", "class U {\n"
                                         "  Object a() { return (Runnable) this::size; }\n"
                                         "  Object b() { return (Runnable) Till:: size; }\n"
                                         "  Object c() { return this.size; }\n"
                                         "  Object d() { return size; }\n"
                                         "  Object e() { return this.size(); }\n}\n"),
              "::::...");
    EXPECT_EQ(colons_before_size("kotlin", "class U {\n    fun a() = this::size\n"
                                           "    fun b() = Till::size\n"
                                           "    fun c(t: Till) = t::size\n"
                                           "    fun d() = listOf(1).map(::size)\n"
                                           "    fun e() = this.size\n    fun f() = size\n"
                                           "    fun g() = this.size()\n}\n"),
              "::::::::...");
    EXPECT_EQ(colons_before_size("php", "<?php\nfunction a() { return Till::$size; }\n"), ".");
}

TEST(ColonsBeforeAName, AreToldBehindACommentToo) {
    EXPECT_EQ(colons_before_size("java",
                                 "class U {\n"
                                 "  Object a() { return (Runnable) this:: /* its own */ size; }\n"
                                 "  Object b() { return (Runnable) this:: // its own\n"
                                 "      size; }\n"
                                 "  Object c() { return (Runnable) this::<Integer>size; }\n"
                                 "  Object d() { return this. /* its own */ size; }\n"
                                 "  Object e(int a) { return a > /* the */ size; }\n}\n"),
              "::::::..");
    EXPECT_EQ(colons_before_size("kotlin", "class U {\n    fun a() = this:: /* its own */ size\n"
                                           "    fun b() = listOf(1).map(:: /* the */ size)\n"
                                           "    fun c() = this. /* its own */ size\n"
                                           "    fun d() = 1 > /* the */ size\n}\n"),
              "::::..");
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
               "p/a.kt:Store.grow", "candidate"),
        kotlin("a property", "package p\nval size = 1\nfun run() = listOf(1).map(::size)\n",
               "r/use.kt:size", "certain")));

EdgeCase java(const char* what, const std::string& body, const std::string& to,
              const std::string& expected) {
    return {what,
            {{"a/Till.java", "package a;\nclass Till { int undock() { return 1; } }\n"},
             {"a/Low.java", "package a;\nclass Low extends Till {\n  int undock;\n"
                            "  Object run() { return " +
                                body + "; }\n}\n"},
             {"a/Point.java", "package a;\nrecord Point(int undock) {}\n"}},
            "a/Low.java:Low.run",
            to,
            expected};
}

const std::string kMethod = "a/Till.java:Till.undock";
const std::string kField = "a/Low.java:Low.undock";

INSTANTIATE_TEST_SUITE_P(
    Java, CallableReferences,
    ::testing::Values(
        java("on this, the method it inherits", "(Runnable) this::undock", kMethod, "certain"),
        java("on this, no field", "(Runnable) this::undock", kField, "none"),
        java("on the class, the method", "(Function<Low, Integer>) Low::undock", kMethod,
             "certain"),
        java("on the class, no field", "(Function<Low, Integer>) Low::undock", kField, "none"),
        java("read, the field", "this.undock", kField, "certain"),
        java("read, no method", "this.undock", kMethod, "none"),
        java("on super", "(Runnable) super::undock", kMethod, "certain"),
        java("a record's accessor", "(Function<Point, Integer>) Point::undock",
             "a/Point.java:Point.undock", "certain")));

/// `body` in a method with a parameter `t`, of a class that inherits `held` and `HELD`.
EdgeCase java_value(const char* what, const std::string& body, const std::string& expected) {
    return {what,
            {{"a/Till.java", "package a;\nclass Till {\n  int undock() { return 1; }\n"
                             "  static Till make() { return new Till(); }\n"
                             "  Till self() { return this; }\n}\n"},
             {"a/Far.java", "package a;\nclass Far { int undock() { return 2; } }\n"},
             {"a/Conf.java", "package a;\nclass Conf { static final Till MAIN = new Till(); }\n"},
             {"a/Base.java", "package a;\nclass Base {\n  static final Till HELD = new Till();\n"
                             "  Till held = new Till();\n}\n"},
             {"a/Use.java", "package a;\nimport java.util.List;\nclass Use extends Base {\n"
                            "  static final Till MAIN = new Till();\n  Till till = new Till();\n"
                            "  Far far = new Far();\n  Till mine() { return till; }\n"
                            "  void all(Till t, List<Till> list, lib.Box box) { " +
                                body + " }\n  void run(Runnable r) {}\n}\n"}},
            "a/Use.java:Use.all",
            "a/Till.java:Till.undock",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    JavaValues, CallableReferences,
    ::testing::Values(
        java_value("a field", "run(till::undock);", "certain"),
        java_value("a field of this", "run(this.till::undock);", "certain"),
        java_value("a parameter", "run(t::undock);", "certain"),
        java_value("a local", "Till z = new Till(); run(z::undock);", "certain"),
        java_value("a local of no written type", "var z = new Till(); run(z::undock);", "certain"),
        java_value("a lambda's parameter", "list.forEach(x -> run(x::undock));", "certain"),
        java_value("a constant", "run(MAIN::undock);", "certain"),
        java_value("another class's constant", "run(Conf.MAIN::undock);", "certain"),
        java_value("a new one", "run(new Till()::undock);", "certain"),
        java_value("what a method gives", "run(mine()::undock);", "certain"),
        java_value("what a static method gives", "run(Till.make()::undock);", "certain"),
        java_value("at the end of a chain", "run(t.self()::undock);", "certain"),
        java_value("the class", "run(Till::undock);", "certain"),
        java_value("an inherited field", "run(held::undock);", "candidate"),
        java_value("an inherited constant", "run(HELD::undock);", "candidate"),
        java_value("what nobody knows", "run(pick()::undock);", "candidate"),
        java_value("of another class", "run(far::undock);", "none"),
        java_value("of a library's class", "run(box::undock);", "none"),
        java_value("a class that is not here", "run(Math::undock);", "none")));

} // namespace
