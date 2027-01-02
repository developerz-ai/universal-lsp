// A bare name in a class is looked for in all that the class has, what it inherits too, before the
// class or the file around it is (Overloads::inherited_around). In Dart what the file declares
// comes first.
#include "edge_cases.hpp"

#include <map>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class InheritedScopes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(InheritedScopes, ComeBeforeWhatIsAroundTheClass) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `use`, in Outer.java beside `base`, whose body `go` of `Outer.In` is asked for `to`.
EdgeCase java(const char* what, const std::string& base, const std::string& outer,
              const std::string& to, const std::string& expected = "certain") {
    return {what,
            {{"a/Base.java", "package a;\n" + base + "\n"}, {"b/Outer.java", outer + "\n"}},
            "b/Outer.java:Outer.In.go",
            to,
            expected};
}

const std::string kBase = "public class Base { protected void hit() {} protected int size; }";
const std::string kHead = "package b;\nimport a.Base;\n";
const std::string kBoth = "  void hit() {}\n  int size;\n";
const std::string kGo = "void go() { hit(); int x = size; }";

INSTANTIATE_TEST_SUITE_P(
    Java, InheritedScopes,
    ::testing::Values(
        java("a method of the base", kBase,
             kHead + "class Outer {\n" + kBoth + "  class In extends Base { " + kGo + " }\n}",
             "a/Base.java:Base.hit"),
        java("not the one around", kBase,
             kHead + "class Outer {\n" + kBoth + "  class In extends Base { " + kGo + " }\n}",
             "b/Outer.java:Outer.hit", "none"),
        java("a field of it", kBase,
             kHead + "class Outer {\n" + kBoth + "  class In extends Base { " + kGo + " }\n}",
             "a/Base.java:Base.size"),
        java("its own before either", kBase,
             kHead + "class Outer {\n" + kBoth + "  class In extends Base { void hit() {} " + kGo +
                 " }\n}",
             "b/Outer.java:Outer.In.hit"),
        java("what the class around it inherits", kBase,
             kHead + "class Outer extends Base {\n  class In { " + kGo + " }\n}",
             "a/Base.java:Base.hit"),
        java("a field that the class around it inherits", kBase,
             kHead + "class Outer extends Base {\n  class In { " + kGo + " }\n}",
             "a/Base.java:Base.size"),
        java("a private one is not inherited", "public class Base { private void hit() {} }",
             kHead + "class Outer {\n" + kBoth + "  class In extends Base { " + kGo + " }\n}",
             "b/Outer.java:Outer.hit"),
        java("nor one of another package", "public class Base { void hit() {} }",
             kHead + "class Outer {\n" + kBoth + "  class In extends Base { " + kGo + " }\n}",
             "b/Outer.java:Outer.hit"),
        java("a constant of an interface", "public interface Base { int size = 1; }",
             kHead + "class Outer {\n" + kBoth + "  class In implements Base { " + kGo + " }\n}",
             "a/Base.java:Base.size"),
        // Nothing says what a library's class has: the one that is here is taken.
        java("where the base is not here", "class Other {}",
             "package b;\nimport lib.Gone;\nclass Outer {\n" + kBoth +
                 "  class In extends Gone { " + kGo + " }\n}",
             "b/Outer.java:Outer.hit")));

EdgeCase two(const char* what, std::map<std::string, std::string> files, const std::string& from,
             const std::string& to, const std::string& expected = "certain") {
    return {what, {files.begin(), files.end()}, from, to, expected};
}

const std::string kKotlinBase =
    "package k\nopen class Base {\n  fun hit() {}\n  val size = 1\n  private fun own() {}\n}\n";
const std::string kSharpBase = "namespace S;\npublic class Base {\n"
                               "  protected static void Hit() {}\n  static void Own() {}\n}\n";

INSTANTIATE_TEST_SUITE_P(
    Others, InheritedScopes,
    ::testing::Values(
        two("Kotlin, an inner class",
            {{"Base.kt", kKotlinBase},
             {"Outer.kt", "package k\nclass Outer {\n  fun hit() {}\n"
                          "  inner class In : Base() { fun go() { hit() } }\n}\n"}},
            "Outer.kt:Outer.In.go", "Base.kt:Base.hit"),
        two("Kotlin, beside a function of the file",
            {{"Base.kt", kKotlinBase},
             {"Use.kt", "package k\nfun hit() {}\nclass In : Base() { fun go() { hit() } }\n"}},
            "Use.kt:In.go", "Base.kt:Base.hit"),
        two("Kotlin, a property beside one of the file",
            {{"Base.kt", kKotlinBase},
             {"Use.kt", "package k\nval size = 2\nclass In : Base() { fun go() { size } }\n"}},
            "Use.kt:In.go", "Base.kt:Base.size"),
        two("Kotlin, in an extension",
            {{"Base.kt", kKotlinBase},
             {"Use.kt", "package k\nfun hit() {}\nfun Base.go() { hit() }\n"}},
            "Use.kt:Base.go", "Base.kt:Base.hit"),
        two("Kotlin, a private one",
            {{"Base.kt", kKotlinBase},
             {"Use.kt", "package k\nfun own() {}\nclass In : Base() { fun go() { own() } }\n"}},
            "Use.kt:In.go", "Use.kt:own"),
        two("Kotlin, that takes no such call",
            {{"Base.kt", kKotlinBase},
             {"Use.kt", "package k\nfun hit(n: Int) {}\n"
                        "class In : Base() { fun go() { hit(1) } }\n"}},
            "Use.kt:In.go", "Use.kt:hit"),
        two("C#",
            {{"Base.cs", kSharpBase},
             {"Outer.cs", "namespace S;\npublic class Outer {\n  static void Hit() {}\n"
                          "  class In : Base { void Go() { Hit(); } }\n}\n"}},
            "Outer.cs:S.Outer.In.Go", "Base.cs:S.Base.Hit"),
        two("C#, one that says no access is private",
            {{"Base.cs", kSharpBase},
             {"Outer.cs", "namespace S;\npublic class Outer {\n  static void Own() {}\n"
                          "  class In : Base { void Go() { Own(); } }\n}\n"}},
            "Outer.cs:S.Outer.In.Go", "Outer.cs:S.Outer.Own"),
        two("C#, what the class around it inherits",
            {{"Base.cs", kSharpBase},
             {"Outer.cs", "namespace S;\npublic class Outer : Base {\n"
                          "  class In { void Go() { Hit(); } }\n}\n"}},
            "Outer.cs:S.Outer.In.Go", "Base.cs:S.Base.Hit"),
        two("Scala",
            {{"Base.scala", "package sc\nclass Base { def hit() = 1 }\n"},
             {"Outer.scala", "package sc\nclass Outer {\n  def hit() = 2\n"
                             "  class In extends Base { def go() = hit() }\n}\n"}},
            "Outer.scala:Outer.In.go", "Base.scala:Base.hit"),
        two("Swift, beside a function of the file",
            {{"a.swift", "class Base { func hit() {} }\nfunc hit() {}\n"
                         "class In: Base { func go() { hit() } }\n"}},
            "a.swift:In.go", "a.swift:Base.hit"),
        two("Dart asks the file first",
            {{"a.dart", "class Base { void hit() {} }\nvoid hit() {}\n"
                        "class In extends Base { void go() { hit(); } }\n"}},
            "a.dart:In", "a.dart:hit")));

} // namespace
