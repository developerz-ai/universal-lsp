// What a rule passes over when it chooses among several of a name is not proven to be another: a
// method that a class inherits beside its own overload, or that another part of the class has. An
// edge to the one chosen is certain only where the number of arguments decides it.
#include "edge_cases.hpp"
#include "override_edges.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PassedOver : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PassedOver, IsNotProvenToBeAnother) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kInherited = "Till.open";
const std::string kOwn = "Big.open";

EdgeCase java(const char* what, const std::string& body, const std::string& to,
              const std::string& expected) {
    return {what,
            {{"a/Till.java", "package a;\nclass Till {\n  void open(String s) {}\n"
                             "  void shut() {}\n  void keep(String s) {}\n"
                             "  private void lock(String s) {}\n}\n"},
             {"a/Big.java", "package a;\nclass Big extends Till {\n  void open(int n) {}\n"
                            "  void shut(int n) {}\n  void keep(String s) {}\n"
                            "  void lock(int n) {}\n  void run(Big b, Till t) { " +
                                body + " }\n}\n"}},
            "a/Big.java:Big.run",
            (to.starts_with("Till") ? "a/Till.java:" : "a/Big.java:") + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Java, PassedOver,
    ::testing::Values(java("inherited, on this", "this.open(\"x\");", kInherited, "candidate"),
                      java("own, on this", "this.open(\"x\");", kOwn, "candidate"),
                      java("inherited, bare", "open(\"x\");", kInherited, "candidate"),
                      java("inherited, on a value", "b.open(\"x\");", kInherited, "candidate"),
                      java("inherited, no call", "Runnable r = b::open;", kInherited, "candidate"),
                      java("on super", "super.open(\"x\");", kInherited, "certain"),
                      java("on a value of the base", "t.open(\"x\");", kInherited, "certain"),
                      java("the number decides, inherited", "shut();", "Till.shut", "certain"),
                      java("the number decides, own", "shut(1);", "Big.shut", "certain"),
                      java("no other one", "shut(1);", "Till.shut", "none"),
                      java("an override, own", "keep(\"x\");", "Big.keep", "certain"),
                      java("an override, inherited", "keep(\"x\");", "Till.keep", "none"),
                      java("a private one is not inherited", "lock(1);", "Big.lock", "certain")));

EdgeCase one_file(const char* what, const char* path, const std::string& source,
                  const std::string& to, const std::string& expected) {
    const std::string at = path;
    return {what, {{at, source}}, at + ":Big.run", at + ":" + to, expected};
}

EdgeCase kotlin(const char* what, const std::string& body, const std::string& to,
                const std::string& expected) {
    return one_file(what, "a.kt",
                    "package a\nopen class Till { fun open(s: String) {} }\n"
                    "fun open(c: Char) {}\nfun over(n: Int, m: Int) {}\n"
                    "class Big : Till() {\n  fun open(n: Int) {}\n  fun over(n: Int) {}\n"
                    "  fun run(b: Big) { " +
                        body + " }\n}\n",
                    to, expected);
}

/// `shown` in a class whose `run()` calls `open` with `given`.
EdgeCase cpp(const char* what, const std::string& shown, const std::string& given,
             const std::string& to, const std::string& expected) {
    return {what,
            {{"a.cpp", "struct Till { void open(const char* s) {} };\nstruct Big : Till {\n  " +
                           shown + "\n  void open(int n) {}\n  void run() { this->open(" + given +
                           "); }\n};\n"}},
            "a.cpp:Big::run",
            "a.cpp:" + to,
            expected};
}

EdgeCase csharp(const char* what, const std::string& body, const std::string& to,
                const std::string& expected) {
    return one_file(what, "a.cs",
                    "class Till { public void Open() {} public void Shut(string s) {} }\n"
                    "class Big : Till {\n  public void Open(int n) {}\n"
                    "  public void Shut(int n) {}\n  void run(Big b) { " +
                        body + " }\n}\n",
                    to, expected);
}

INSTANTIATE_TEST_SUITE_P(
    OthersThatOverload, PassedOver,
    ::testing::Values(kotlin("Kotlin, on this", "this.open(\"x\")", kInherited, "candidate"),
                      kotlin("Kotlin, bare", "open(\"x\")", kInherited, "candidate"),
                      kotlin("Kotlin, on a value", "b.open(\"x\")", kInherited, "candidate"),
                      kotlin("Kotlin, the file's, bare", "open(\"x\")", "open", "candidate"),
                      kotlin("Kotlin, the file's, on this", "this.open(\"x\")", "open", "none"),
                      kotlin("Kotlin, the number decides", "over(1)", "Big.over", "certain"),
                      cpp("C++, shown by a using", "using Till::open;", "\"x\"", "Till::open",
                          "candidate"),
                      cpp("C++, shown by a using, the own one", "using Till::open;", "\"x\"",
                          "Big::open", "candidate"),
                      cpp("C++, hidden", "", "1", "Till::open", "none"),
                      cpp("C++, the one that hides", "", "1", "Big::open", "certain"),
                      csharp("C#, on base", "base.Open();", "Till.Open", "certain"),
                      csharp("C#, on base, not its own", "base.Shut(\"x\");", "Big.Shut", "none"),
                      csharp("C#, on this", "this.Shut(\"x\");", "Till.Shut", "candidate"),
                      csharp("C#, the number decides", "b.Open();", "Till.Open", "certain")));

/// `body` in a class with the method `own`, which is built on one with `base`.
EdgeCase swift(const char* what, const std::string& base, const std::string& own,
               const std::string& body, const std::string& to, const std::string& expected) {
    return one_file(what, "a.swift",
                    "class Till { " + base + " }\nclass Big: Till {\n  " + own +
                        "\n  func run(b: Big, s: String) { " + body + " }\n}\n",
                    to, expected);
}

const std::string kOfString = "func open(_ s: String) {}";
const std::string kOfInt = "func open(_ n: Int) {}";

/// `open(a0: String, a1: String)`, of so many that the list is not kept: of two such methods nobody
/// knows that they take the same.
std::string of_many(const std::string& label, const std::string& each) {
    std::string out = "open(";
    for (int i = 0; i < 65; ++i) {
        out += (i == 0 ? "" : ", ") + label + std::to_string(i) + ": " + each;
    }
    return out + ")";
}

// Swift's labels are part of a name, and no call has them here. Two methods that one call may write
// the same are both meant by it; of two that differ the nearest is, and a rename of the other asks
// (EngineMcpPassedOver).
INSTANTIATE_TEST_SUITE_P(
    Swift, PassedOver,
    ::testing::Values(
        swift("on self", kOfString, kOfInt, "self.open(s)", kInherited, "candidate"),
        swift("on self, the own one", kOfString, kOfInt, "self.open(s)", kOwn, "candidate"),
        swift("on a value", kOfString, kOfInt, "b.open(s)", kInherited, "candidate"),
        swift("no call", kOfString, kOfInt, "let f = b.open", kInherited, "candidate"),
        swift("one more of a variadic, which has no label",
              "func open(values: String, _ tail: String) {}", "func open(values: Int...) {}",
              "b.open(values: s, s)", kInherited, "candidate"),
        swift("a variadic starts with its label", kOfString, "func open(values: Int...) {}",
              "b.open(s)", kOwn, "certain"),
        swift("lists too long to be kept", "func " + of_many("a", "String") + " {}",
              "func " + of_many("b", "String") + " {}", "b." + of_many("b", "s"), kInherited,
              "candidate"),
        swift("on super", kOfString, kOfInt, "super.open(s)", kInherited, "certain"),
        swift("another label", "func open(with s: String) {}", kOfInt, "self.open(with: s)", kOwn,
              "certain"),
        swift("one that is needed as well", "func open(_ s: String, twice: Bool) {}", kOfInt,
              "self.open(1)", kOwn, "certain"),
        swift("one that has a default", "func open(_ s: String, twice: Bool = false) {}", kOfInt,
              "self.open(s)", kOwn, "candidate"),
        swift("as many as there are", "func open(_ s: String...) {}",
              "func open(_ n: Int, _ m: Int) {}", "self.open(s, s)", kOwn, "candidate"),
        swift("a block behind the call", "func open(_ s: String, then: () -> Void) {}",
              "func open(_ n: Int, done: () -> Void) {}", "self.open(s) {}", kOwn, "candidate"),
        swift("a list of the same", "func open(_ ns: [Int]) {}", kOfInt, "self.open([1])", kOwn,
              "candidate"),
        swift("an override", kOfInt, "override " + kOfInt, "self.open(1)", kOwn, "certain"),
        swift("an override of one of two", kOfInt + "; func open(_ ns: [Int]) {}",
              "override " + kOfInt, "self.open([1])", kOwn, "candidate"),
        swift("one of the class, on a value", "static " + kOfString, kOfInt, "b.open(1)", kOwn,
              "certain"),
        swift("one that a subclass may override, on the class", "class " + kOfString,
              "static " + kOfInt, "Big.open(1)", kOwn, "candidate"),
        one_file("the override of what takes the parameter of a type", "a.swift",
                 "class Till<T> { func open(_ x: T) {} }\nclass Big: Till<Int> {\n"
                 "  override func open(_ x: Int) {}\n  func run() { self.open(1) }\n}\n",
                 kOwn, "certain"),
        one_file("what a protocol asks for", "a.swift",
                 "protocol Till { associatedtype T; func open(_ x: T) }\nstruct Big: Till {\n"
                 "  func open(_ x: Int) {}\n  func run() { self.open(1) }\n}\n",
                 kOwn, "certain")));

/// `body` in a class whose other methods stand in an `extension` of another file.
EdgeCase extended(const char* what, const std::string& there, const std::string& to,
                  const std::string& expected) {
    return {what,
            {{"Big.swift",
              "class Big {\n  " + kOfInt + "\n  func run(s: String) { self.open(s) }\n}\n"},
             {"More.swift", "extension Big { " + there + " }\n"}},
            "Big.swift:Big.run",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    AnExtensionOfAnotherFile, PassedOver,
    ::testing::Values(
        extended("has one", kOfString, "More.swift:Big.open", "candidate"),
        extended("the own one", kOfString, "Big.swift:Big.open", "candidate"),
        extended("with a label", "func open(with s: String) {}", "Big.swift:Big.open", "certain"),
        extended("for itself alone", "private " + kOfString, "Big.swift:Big.open", "certain")));

// `Runnable` and `String`, `Int` and `List<Int>`: nobody says here that they are one type or two,
// and a method that overrides nothing by its own word is another than the one it inherits.
INSTANTIATE_TEST_SUITE_P(
    OfTypesNobodyKnows, PassedOver,
    ::testing::Values(
        one_file("Java", "a.java",
                 "class Till { void open(Runnable r) {} }\nclass Big extends Till {\n"
                 "  void open(String s) {}\n  void run(Runnable r) { open(r); }\n}\n",
                 kOwn, "candidate"),
        one_file("Java, one type of a library", "a.java",
                 "class Till { void open(Runnable r) {} }\nclass Big extends Till {\n"
                 "  void open(Runnable r) {}\n  void run(Runnable r) { open(r); }\n}\n",
                 kOwn, "certain"),
        one_file("Java, an override by its word", "a.java",
                 "class Till<T> { void open(T x) {} }\nclass Big extends Till<Integer> {\n"
                 "  @Override void open(Integer x) {}\n  void run() { open(1); }\n}\n",
                 kOwn, "certain"),
        one_file("Java, what an interface asks for", "a.java",
                 "interface Till<T> { void open(T x); }\nclass Big implements Till<Integer> {\n"
                 "  public void open(Integer x) {}\n  void run() { open(1); }\n}\n",
                 kOwn, "certain"),
        one_file("Kotlin", "a.kt",
                 "open class Till { fun open(ns: List<Int>) {} }\nclass Big : Till() {\n"
                 "  fun open(n: Int) {}\n  fun run() { open(listOf(1)) }\n}\n",
                 kOwn, "candidate"),
        one_file("Kotlin, an override of one of two", "a.kt",
                 "open class Till {\n  open fun open(n: Int) {}\n  fun open(ns: List<Int>) {}\n}\n"
                 "class Big : Till() {\n  override fun open(n: Int) {}\n"
                 "  fun run() { open(listOf(1)) }\n}\n",
                 kOwn, "candidate"),
        one_file("C#", "a.cs",
                 "class Till { public void open(List<int> ns) {} }\nclass Big : Till {\n"
                 "  public void open(int n) {}\n  void run(List<int> l) { open(l); }\n}\n",
                 kOwn, "candidate")));

/// `body` in `run()`, `static` or not, of a class with a static `open(int)` that is built on one
/// whose `open(String)` is of an instance.
EdgeCase java_instance(const char* what, const std::string& word, const std::string& body,
                       const std::string& expected) {
    return one_file(what, "a.java",
                    "class Till { void open(String s) {} }\nclass Big extends Till {\n"
                    "  static void open(int n) {}\n  " +
                        word + "void run(Big b) { " + body + " }\n}\n",
                    kOwn, expected);
}

INSTANTIATE_TEST_SUITE_P(
    OneOfAnInstance, PassedOver,
    ::testing::Values(
        java_instance("on the class", "", "Big.open(1);", "certain"),
        java_instance("on a value", "", "b.open(1);", "candidate"),
        java_instance("bare", "", "open(1);", "candidate"),
        java_instance("bare, in a static method", "static ", "open(1);", "certain"),
        java_instance("named, not called", "", "IntConsumer c = Big::open;", "candidate"),
        one_file("C#, on the class", "a.cs",
                 "class Till { public void open(string s) {} }\nclass Big : Till {\n"
                 "  public static void open(int n) {}\n  void run() { Big.open(1); }\n}\n",
                 kOwn, "certain")));

/// `body` in a method of the second part, which writes an interface's `Open()` for itself alone.
EdgeCase part(const char* what, const std::string& body, const std::string& expected) {
    return {
        what,
        {{"A.cs", "public partial class Till { public void Open() {} }\n"},
         {"B.cs", "public interface IDoor { void Open(); }\npublic partial class Till : IDoor {\n"
                  "  void IDoor.Open() {}\n  public static void Open(string s) {}\n"
                  "  void Run() { " +
                      body + " }\n}\n"}},
        "B.cs:Till.Run",
        "A.cs:Till.Open",
        expected};
}

/// `Big.of(1)` in a class of package `at` that is `built_on` something, where the class that Big
/// extends has `word static void of(String s)`.
EdgeCase seen(const char* what, const std::string& at, const std::string& built_on,
              const std::string& word, const std::string& expected) {
    return {what,
            {{"a/Till.java",
              "package a;\npublic class Till { " + word + " static void of(String s) {} }\n"},
             {"a/Big.java", "package a;\npublic class Big extends Till { public static void of(int "
                            "n) {} }\n"},
             {at + "/Use.java", "package " + at + ";\nimport a.Big;\nclass Use " + built_on +
                                    " { void run() { Big.of(1); } }\n"}},
            at + "/Use.java:Use.run",
            "a/Big.java:Big.of",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    WhatThePlaceMayName, PassedOver,
    ::testing::Values(seen("a public one", "b", "", "public", "candidate"),
                      seen("one of the package", "a", "", "", "candidate"),
                      seen("one of another package", "b", "", "", "certain"),
                      seen("a protected one, in the package", "a", "", "protected", "candidate"),
                      seen("a protected one, elsewhere", "b", "", "protected", "certain"),
                      seen("a protected one, in a class built on it", "b", "extends Big",
                           "protected", "candidate"),
                      seen("a private one", "a", "", "private", "certain")));

INSTANTIATE_TEST_SUITE_P(PartsOfAClass, PassedOver,
                         ::testing::Values(part("bare", "Open();", "candidate"),
                                           part("on this", "this.Open();", "candidate"),
                                           part("with an argument", "Open(\"x\");", "none")));

/// `body` in a class beside a record `Point(int x, int y)` that has `more`, and implements HasX.
EdgeCase record(const char* what, const std::string& more, const std::string& body,
                const std::string& to, const std::string& expected) {
    return {what,
            {{"g/HasX.java", "package g;\ninterface HasX { int x(); }\n"},
             {"g/Point.java",
              "package g;\nrecord Point(int x, int y) implements HasX {" + more + "}\n"},
             {"g/Use.java",
              "package g;\nclass Use { Object run(HasX h, Point p) { return " + body + "; } }\n"}},
            "g/Use.java:Use.run",
            to,
            expected};
}

const std::string kComponent = "g/Point.java:Point.x";
const std::string kAsked = "g/HasX.java:HasX.x";

INSTANTIATE_TEST_SUITE_P(
    ARecordsAccessor, PassedOver,
    ::testing::Values(record("called", "", "p.x()", kComponent, "certain"),
                      record("called, not the interface's", "", "p.x()", kAsked, "none"),
                      record("named", "", "(ToIntFunction<Point>) Point::x", kComponent, "certain"),
                      record("on the interface", "", "h.x()", kAsked, "certain")));

TEST(ARecordsComponent, IsWhatItsInterfaceAsksFor) {
    const std::string has = "package g;\ninterface HasX { int x(); int x(int by); }\n";
    const auto point = [&](const std::string& body) {
        return test::Files{
            {"g/HasX.java", has},
            {"g/Point.java",
             "package g;\nrecord Point(int x, int y) implements HasX {" + body + "}\n"}};
    };
    test::expect_overrides(
        {{"its accessor is the interface's method", point(""), "Point.x>HasX.x"},
         {"one that is written is both", point(" public int x() { return 1; } "),
          "Point.x>HasX.x Point.x>Point.x"},
         {"one with a parameter is another",
          {{"g/HasX.java", "package g;\ninterface HasX { int x(int by); }\n"},
           {"g/Point.java", "package g;\nrecord Point(int x) implements HasX {}\n"}},
          ""}});
}

/// `Shape::size` where `a.Shape`, which has no such method, or has it as a component, is imported.
EdgeCase imported(const char* what, const std::string& of_a, const std::string& to,
                  const std::string& expected) {
    return {
        what,
        {{"a/Shape.java", "package a;\npublic " + of_a + "\n"},
         {"b/Shape.java", "package b;\npublic class Shape { public int size() { return 1; } }\n"},
         {"c/Use.java",
          "package c;\nimport a.Shape;\n"
          "class Use { Object run() { return (ToIntFunction<Shape>) Shape::size; } }\n"}},
        "c/Use.java:Use.run",
        to,
        expected};
}

INSTANTIATE_TEST_SUITE_P(
    AnImportedType, PassedOver,
    ::testing::Values(imported("a component", "record Shape(int size) {}",
                               "a/Shape.java:Shape.size", "certain"),
                      imported("a component, not another package's", "record Shape(int size) {}",
                               "b/Shape.java:Shape.size", "none"),
                      imported("a field, not another package's", "class Shape { int size; }",
                               "b/Shape.java:Shape.size", "none")));

} // namespace
