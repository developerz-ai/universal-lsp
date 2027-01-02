// What a call of one of several functions of a name gives, `u.kit().read()`, where nothing says
// which of them it is: the type that all of them give, those a class inherits too, or none.
#include "edge_cases.hpp"

#include <array>
#include <map>
#include <ostream>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

/// A language: the two classes with a method `read`, `Use` with a function of each kind, and who
/// calls them. `@` is what a second function of the name gives, `Kit` or `Kot`.
struct Spoken {
    const char* name;
    const char* ext;
    const char* made;
    const char* use;
    const char* callers;
    const char* sep = ".";
    const char* read = "read";
    const char* dir = "";
};

const Spoken kJava{"Java", ".java",
                   "class Kit { int read() { return 1; } }\n"
                   "class Kot { int read() { return 1; } }\n",
                   "class Use {\n"
                   "  Kit kit() { return null; }\n"
                   "  @ kit(int a) { return null; }\n"
                   "  static Kit far() { return null; }\n"
                   "  static @ far(int a) { return null; }\n"
                   "  void bare() { var k = kit(); k.read(); }\n"
                   "}\n",
                   "class Ask {\n"
                   "  void held(Use u) { var k = u.kit(); k.read(); }\n"
                   "  void chained(Use u) { u.kit(1).read(); }\n"
                   "  void shared() { var k = Use.far(); k.read(); }\n"
                   "}\n"};

const Spoken kCSharp{"C#",
                     ".cs",
                     "class Kit { public int Read() { return 1; } }\n"
                     "class Kot { public int Read() { return 1; } }\n",
                     "class Use {\n"
                     "  public Kit Make() { return null; }\n"
                     "  public @ Make(int a) { return null; }\n"
                     "  public static Kit Far() { return null; }\n"
                     "  public static @ Far(int a) { return null; }\n"
                     "  void bare() { var k = Make(); k.Read(); }\n"
                     "}\n",
                     "class Ask {\n"
                     "  void held(Use u) { var k = u.Make(); k.Read(); }\n"
                     "  void chained(Use u) { u.Make(1).Read(); }\n"
                     "  void shared() { var k = Use.Far(); k.Read(); }\n"
                     "}\n",
                     ".",
                     "Read"};

const Spoken kKotlin{"Kotlin", ".kt",
                     "class Kit { fun read() = 1 }\n"
                     "class Kot { fun read() = 1 }\n",
                     "class Use {\n"
                     "  fun kit(): Kit = Kit()\n"
                     "  fun kit(a: Int): @ = @()\n"
                     "  fun bare() { val k = kit(); k.read() }\n"
                     "}\n"
                     "fun far(): Kit = Kit()\n"
                     "fun far(a: Int): @ = @()\n",
                     "class Ask {\n"
                     "  fun held(u: Use) { val k = u.kit(); k.read() }\n"
                     "  fun chained(u: Use) { u.kit(1).read() }\n"
                     "  fun shared() { val k = far(); k.read() }\n"
                     "}\n"};

const Spoken kSwift{"Swift",
                    ".swift",
                    "class Kit { func read() -> Int { return 1 } }\n"
                    "class Kot { func read() -> Int { return 1 } }\n",
                    "class Use {\n"
                    "  func kit() -> Kit { return Kit() }\n"
                    "  func kit(_ a: Int) -> @ { return @() }\n"
                    "  static func far() -> Kit { return Kit() }\n"
                    "  static func far(_ a: Int) -> @ { return @() }\n"
                    "  func bare() { let k = kit(); k.read() }\n"
                    "}\n",
                    "class Ask {\n"
                    "  func held(u: Use) { let k = u.kit(); k.read() }\n"
                    "  func chained(u: Use) { u.kit(1).read() }\n"
                    "  func shared() { let k = Use.far(); k.read() }\n"
                    "}\n",
                    ".",
                    "read",
                    "Sources/Shop/"};

using Files = std::map<std::string, std::string>;

/// `files`, which are in `dir`, with what says that those of `Sources/Shop` are one module.
Files in_module(const std::string& dir, Files files) {
    if (!dir.empty()) {
        files["Package.swift"] = "let package = Package(name: \"Shop\")\n";
    }
    return files;
}

const Spoken kCpp{"C++",
                  ".cpp",
                  "struct Kit { int read() { return 1; } };\n"
                  "struct Kot { int read() { return 1; } };\n",
                  "struct Use {\n"
                  "  Kit kit() { return {}; }\n"
                  "  @ kit(int a) { return {}; }\n"
                  "  void bare() { auto k = kit(); k.read(); }\n"
                  "};\n"
                  "Kit far() { return {}; }\n"
                  "@ far(int a) { return {}; }\n",
                  "struct Ask {\n"
                  "  void held(Use u) { auto k = u.kit(); k.read(); }\n"
                  "  void chained(Use u) { u.kit(1).read(); }\n"
                  "  void shared() { auto k = far(); k.read(); }\n"
                  "};\n",
                  "::"};

/// `second` for each `@` of `text`.
std::string with(std::string text, const std::string& second) {
    for (auto at = text.find('@'); at != std::string::npos; at = text.find('@', at)) {
        text.replace(at, 1, second);
    }
    return text;
}

struct Asked {
    const char* from;
    bool one_file;
};

void PrintTo(const Spoken& in, std::ostream* out) {
    *out << in.name;
}

constexpr std::array kAsked{Asked{"bare", true},     Asked{"held", true},   Asked{"chained", true},
                            Asked{"shared", true},   Asked{"bare", false},  Asked{"held", false},
                            Asked{"chained", false}, Asked{"shared", false}};

class OverloadsGive : public ::testing::TestWithParam<Spoken> {
protected:
    static std::string edge(const Asked& asked, const std::string& second, const std::string& to) {
        const Spoken& in = GetParam();
        const std::string ext = in.ext;
        const bool cpp = ext == ".cpp";
        const auto use = in.made + with(in.use, second);
        const bool bare = std::string(asked.from) == "bare";
        const auto uses = in.dir + ("use" + ext);
        const auto asks = in.dir + ("ask" + ext);
        auto files = in_module(in.dir, {{uses, use}});
        if (asked.one_file) {
            files[uses] += in.callers;
        } else {
            files[asks] = (cpp ? "#include \"use.cpp\"\n" : "") + std::string(in.callers);
        }
        const auto& at = bare || asked.one_file ? uses : asks;
        const std::string owner = bare ? "Use" : "Ask";
        const EdgeCase one{in.name, files, at + ":" + owner + in.sep + asked.from,
                           uses + ":" + to + in.sep + in.read, ""};
        return test::edge(one);
    }
};

TEST_P(OverloadsGive, TheTypeOfAllOfThem) {
    for (const Asked& asked : kAsked) {
        SCOPED_TRACE(std::string(asked.from) + (asked.one_file ? " in its file" : " in another"));
        EXPECT_EQ(edge(asked, "Kit", "Kit"), "certain");
        EXPECT_NE(edge(asked, "Kit", "Kot"), "certain");
    }
}

TEST_P(OverloadsGive, NothingWhereTheyDiffer) {
    for (const Asked& asked : kAsked) {
        SCOPED_TRACE(std::string(asked.from) + (asked.one_file ? " in its file" : " in another"));
        EXPECT_NE(edge(asked, "Kot", "Kit"), "certain");
        EXPECT_NE(edge(asked, "Kot", "Kot"), "certain");
    }
}

std::string name_of(const ::testing::TestParamInfo<Spoken>& each) {
    const std::string name = each.param.name;
    return name == "C#" ? "CSharp" : name == "C++" ? "Cpp" : name;
}

INSTANTIATE_TEST_SUITE_P(InEach, OverloadsGive,
                         ::testing::Values(kJava, kCSharp, kKotlin, kSwift, kCpp), name_of);

/// `Low` is built on `Use`, of another file, and `go` asks a `Low` for its kit. The files are in
/// `dir`.
EdgeCase low(const char* what, const std::string& ext, const std::string& use,
             const std::string& own, const std::string& asks, const char* to, const char* expected,
             const std::string& dir = "") {
    const bool sharp = ext == ".cs";
    const std::string read = sharp ? ".Read" : ".read";
    const Files files{
        {dir + "use" + ext, use}, {dir + "low" + ext, own}, {dir + "ask" + ext, asks}};
    return {what, in_module(dir, files), dir + "ask" + ext + (sharp ? ":Ask.Go" : ":Ask.go"),
            dir + "use" + ext + ":" + to + read, expected};
}

const std::string kJavaUse = std::string(kJava.made) + "class Use { Kot kit() { return null; } }\n";
const std::string kJavaAsk = "class Ask { void go(Low u) { u.kit().read(); } }\n";
const std::string kKotlinUse =
    std::string(kKotlin.made) + "open class Use { open fun kit(): Kot = Kot() }\n";
const std::string kKotlinAsk = "class Ask { fun go(u: Low) { u.kit().read() } }\n";
const std::string kCSharpUse =
    std::string(kCSharp.made) + "class Use { public virtual Kot Make() { return null; } }\n";
const std::string kCSharpAsk = "class Ask { void Go(Low u) { u.Make().Read(); } }\n";
const std::string kSwiftUse =
    std::string(kSwift.made) + "class Use { func kit() -> Kot { return Kot() } }\n";
const std::string kSwiftAsk = "class Ask { func go(u: Low) { u.kit().read() } }\n";
const std::string kSwiftKit = "class Low: Use { func kit(_ a: Int) -> Kit { return Kit() } }\n";
const std::string kSwiftKot = "class Low: Use { func kit(_ a: Int) -> Kot { return Kot() } }\n";
const std::string kShop = kSwift.dir;

class OverloadsOfABase : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(OverloadsOfABase, AreAskedToo) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

INSTANTIATE_TEST_SUITE_P(
    BesideItsOwn, OverloadsOfABase,
    ::testing::Values(
        low("Java, of another type", ".java", kJavaUse,
            "class Low extends Use { Kit kit(int a) { return null; } }\n", kJavaAsk, "Kit",
            "candidate"),
        low("Java, of the same", ".java", kJavaUse,
            "class Low extends Use { Kot kit(int a) { return null; } }\n", kJavaAsk, "Kot",
            "certain"),
        low("Java, one that it overrides", ".java",
            std::string(kJava.made) + "class Use { Object kit(int a) { return null; } }\n",
            "class Low extends Use { Kit kit(int a) { return null; } }\n",
            "class Ask { void go(Low u) { u.kit(1).read(); } }\n", "Kit", "certain"),
        low("Kotlin, of another type", ".kt", kKotlinUse,
            "class Low : Use() { fun kit(a: Int): Kit = Kit() }\n", kKotlinAsk, "Kit", "candidate"),
        low("Kotlin, of the same", ".kt", kKotlinUse,
            "class Low : Use() { fun kit(a: Int): Kot = Kot() }\n", kKotlinAsk, "Kot", "certain"),
        low("C#, of another type", ".cs", kCSharpUse,
            "class Low : Use { public Kit Make(int a) { return null; } }\n", kCSharpAsk, "Kit",
            "candidate"),
        low("C#, of the same", ".cs", kCSharpUse,
            "class Low : Use { public Kot Make(int a) { return null; } }\n", kCSharpAsk, "Kot",
            "certain"),
        low("Swift, of another type", ".swift", kSwiftUse, kSwiftKit, kSwiftAsk, "Kit", "candidate",
            kShop),
        low("Swift, of the same", ".swift", kSwiftUse, kSwiftKot, kSwiftAsk, "Kot", "certain",
            kShop),
        // Where no file says its module `Use` is most likely that one, and may have what is meant.
        // That the `Kot` of one file is the one of the other is no more than likely, too.
        low("Swift, of another type of a likely base", ".swift", kSwiftUse, kSwiftKit, kSwiftAsk,
            "Kit", "candidate"),
        low("Swift, of the same of a likely base", ".swift", kSwiftUse, kSwiftKot, kSwiftAsk, "Kot",
            "candidate")));

/// Kotlin: `kit()` where the class has two of its own, and the file or another one `outside`.
EdgeCase outside(const char* what, const std::string& own, const std::string& more,
                 const char* expected) {
    return {what,
            {{"use.kt", std::string(kKotlin.made) + "class Use {\n" + own +
                            "  fun bare() { val k = kit(); k.read() }\n}\n"},
             {"more.kt", more}},
            "use.kt:Use.bare",
            "use.kt:Kit.read",
            expected};
}

const std::string kTwoKits = "  fun kit(a: Int): Kit = Kit()\n  fun kit(a: String): Kit = Kit()\n";

/// `body` in a class that has a `kit()` from its base, beside an extension of the name for `Box`.
EdgeCase extended(const char* what, const std::string& body, const char* expected) {
    return {what,
            {{"use.kt", std::string(kKotlin.made) +
                            "class Box\nfun Box.kit(): Kot = Kot()\n"
                            "fun <T> on(what: T, block: T.() -> Unit) {}\n"
                            "open class Low { fun kit(): Kit = Kit() }\n"
                            "class Use : Low() {\n  fun bare() { " +
                            body + " }\n}\n"}},
            "use.kt:Use.bare",
            "use.kt:Kot.read",
            expected};
}

/// `body` in a class that has two of its own, beside an extension for `Box`.
EdgeCase in_a_block(const char* what, const std::string& body, const char* expected) {
    return {what,
            {{"use.kt", std::string(kKotlin.made) +
                            "class Box\nfun Box.kit(): Kot = Kot()\nclass Use {\n" + kTwoKits +
                            "  fun bare(box: Box) { " + body + " }\n}\n"}},
            "use.kt:Use.bare",
            "use.kt:Kit.read",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OutsideTheClass, OverloadsOfABase,
    ::testing::Values(
        outside("Kotlin, none", kTwoKits, "class Other\n", "certain"),
        outside("Kotlin, one of another type", kTwoKits, "fun kit(): Kot = Kot()\n", "candidate"),
        outside("Kotlin, one of the same", kTwoKits, "fun kit(): Kit = Kit()\n", "certain"),
        outside("Kotlin, an extension of what is not around", kTwoKits,
                "fun String.kit(): Kot = Kot()\n", "certain"),
        extended("Kotlin, that is none that is called", "val k = kit(); k.read()", "none"),
        extended("Kotlin, that may be none that is called", "on(\"\") { val k = kit(); k.read() }",
                 "candidate"),
        // What a block runs on is asked of what that is given: the same call.
        in_a_block("Kotlin, in a block on what it gives", "val k = kit(); with(k) { k.read() }",
                   "certain"),
        in_a_block("Kotlin, in a block on what the extension is for",
                   "box.apply { val k = kit(); k.read() }", "candidate")));

/// Kotlin: `u.held()` in another file than `use`, which has a `held` that says no type.
EdgeCase handed_on(const char* what, const std::string& use, const char* to, const char* expected) {
    return {what,
            {{"use.kt", std::string(kKotlin.made) + use},
             {"ask.kt", "class Ask { fun go(u: Use) { u.held().read() } }\n"}},
            "ask.kt:Ask.go",
            std::string("use.kt:") + to + ".read",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    HandedOn, OverloadsOfABase,
    ::testing::Values(
        handed_on("Kotlin, by a method of the class",
                  "class Use {\n" + kTwoKits + "  fun held() = kit(1)\n}\n", "Kit", "certain"),
        handed_on("Kotlin, by one of a class beside two functions",
                  "fun kit(a: Int): Kit = Kit()\nfun kit(a: String): Kit = Kit()\n"
                  "class Use { fun held() = kit(1) }\n",
                  "Kit", "certain"),
        handed_on("Kotlin, one of another type",
                  "class Use {\n  fun kit(a: Int): Kit = Kit()\n  fun kit(a: String): Kot = Kot()\n"
                  "  fun held() = kit(1)\n}\n",
                  "Kot", "candidate"),
        // `kit()` is the one of `Low`, and no extension of a Box, which nothing around is.
        handed_on(
            "Kotlin, beside an extension of another type",
            "class Box\nfun Box.kit(): Kot = Kot()\nopen class Low { fun kit(): Kit = Kit() }\n"
            "class Use : Low() { fun held() = kit() }\n",
            "Kot", "candidate")));

/// A class with a type parameter that has two of its own, in the file that asks it.
EdgeCase of_a_generic(const char* what, const Spoken& in, const std::string& use,
                      const std::string& ask, const char* second, const char* expected) {
    const std::string file = std::string(in.dir) + "use" + in.ext;
    return {what, in_module(in.dir, {{file, in.made + with(use, second) + ask}}), file + ":Ask.go",
            file + ":Kit." + in.read, expected};
}

const std::string kJavaOf =
    "class Use<T> { Kit kit() { return null; } @ kit(int a) { return null; } }\n";
const std::string kJavaGo = "class Ask { void go(Use<Kit> u) { var k = u.kit(); k.read(); } }\n";
const std::string kKotlinOf =
    "class Use<T> {\n  fun kit(): Kit = Kit()\n  fun kit(a: Int): @ = @()\n}\n";
const std::string kKotlinGo = "class Ask { fun go(u: Use<Kit>) { val k = u.kit(); k.read() } }\n";

INSTANTIATE_TEST_SUITE_P(
    OfAGenericClass, OverloadsOfABase,
    ::testing::Values(
        of_a_generic("Java, of one type", kJava, kJavaOf, kJavaGo, "Kit", "certain"),
        of_a_generic("Java, of two", kJava, kJavaOf, kJavaGo, "Kot", "candidate"),
        of_a_generic("Kotlin, of one type", kKotlin, kKotlinOf, kKotlinGo, "Kit", "certain"),
        of_a_generic("Kotlin, of two", kKotlin, kKotlinOf, kKotlinGo, "Kot", "candidate")));

/// `low.kit().read()` in `from`, where Low has a public `Kit kit()` and inherits a protected `Kot
/// kit(int)` from Base.
EdgeCase protected_beside(const char* what, const std::string& from, const std::string& ask,
                          const char* expected) {
    return {what,
            {{"p/Base.java", "package p;\npublic class Base {\n"
                             "  protected Kot kit(int n) { return null; }\n}\n"},
             {"p/Kit.java", "package p;\npublic class Kit { public void read() {} }\n"},
             {"p/Kot.java", "package p;\npublic class Kot { public void read() {} }\n"},
             {"p/Low.java", "package p;\npublic class Low extends Base {\n"
                            "  public Kit kit() { return null; }\n}\n"},
             {from, ask + " { void ask(Low low) { low.kit().read(); } }\n"}},
            from + ":Ask.ask",
            "p/Kit.java:Kit.read",
            expected};
}

class ProtectedBeside : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(ProtectedBeside, CountsWhereItMayBeCalled) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

INSTANTIATE_TEST_SUITE_P(
    OfJava, ProtectedBeside,
    ::testing::Values(
        protected_beside("another package cannot call it", "q/Ask.java",
                         "package q;\nimport p.Low;\nclass Ask", "certain"),
        protected_beside("its own package can", "p/Ask.java", "package p;\nclass Ask", "candidate"),
        protected_beside("so can a class that is built on one", "q/Ask.java",
                         "package q;\nimport p.Low;\nclass Ask extends Low", "candidate")));

} // namespace
