// A Kotlin extension on a type that is not here, `fun String.toUrl()`, called on a value of it.
// The library may have one of the name, so it is certain where nothing else can be meant: the type
// is told, a scope shows it before any other, and neither it nor the call has an argument. Named by
// an import, or for the type as it is told, it is the only one of the name. Else a candidate.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

const std::string kSure = "resolved";
const std::string kOnly = "name_unique";
const std::string kMaybe = "heuristic of 1";
const std::string kNone;

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// What `go` of app/App.kt calls or reads of the other files, as the edge says it.
std::string used(const std::string& all) {
    std::string out;
    for (std::size_t at = 0; at < all.size();) {
        const auto line = all.substr(at, all.find('\n', at) - at);
        at += line.size() + 1;
        const auto open = line.find('[');
        if (line.starts_with("app/App.kt:go -") && line.find("-> lib/") != std::string::npos &&
            line.find(" -references") == std::string::npos) {
            out += (out.empty() ? "" : ", ") + line.substr(open + 1, line.find(']') - open - 1);
        }
    }
    return out;
}

struct Case {
    std::string lib; // lib/Lib.kt, of package shop
    std::string app; // app/App.kt, of package app
    std::string want;
};

void check(const std::vector<Case>& cases) {
    for (const auto& c : cases) {
        const auto all = edges(
            {{"lib/Lib.kt", "package shop\n" + c.lib}, {"app/App.kt", "package app\n" + c.app}});
        EXPECT_EQ(used(all), c.want) << c.lib << "---\n" << c.app << "---\n" << all;
    }
}

const std::string kUrl = "class Url { companion object {\n"
                         "  fun String.toUrl(): Url = Url()\n"
                         "  fun of(): Url = Url()\n"
                         "  val EMPTY = Url()\n} }\n";
const std::string kHash = "fun File.hash(): Int = 1\n";
const std::string kFile = "import java.io.File\n";

TEST(KotlinCompanion, AnImportNamesWhatItHas) {
    check({
        {kUrl, "import shop.Url.Companion.of\nfun go() { of() }\n", kSure},
        {kUrl, "import shop.Url.Companion.EMPTY\nfun go() { print(EMPTY) }\n", kSure},
        {kUrl, "import shop.Url.Companion.of as make\nfun go() { make() }\n", kSure},
        {kUrl, "import shop.Uri.Companion.of\nfun go() { of() }\n", kNone},
        {"class Out { class Url { companion object { fun of() {} } } }\n",
         "import shop.Out.Url.Companion.of\nfun go() { of() }\n", kSure},
    });
}

TEST(KotlinLibraryExtension, IsCertainOnAValueOfTheTypeItIsFor) {
    const std::string to = "import shop.Url.Companion.toUrl\n";
    check({
        {kUrl, to + "fun go() { \"a\".toUrl() }\n", kSure},
        {kUrl, to + "fun go(n: Int) { \"a$n\".toUrl() }\n", kSure},
        {kUrl, to + "fun go(s: String) { s.toUrl() }\n", kSure},
        {kUrl, to + "fun go(s: String?) { s?.toUrl() }\n", kSure},
        {kUrl, "import shop.Url.Companion.*\nfun go(s: String) { s.toUrl() }\n", kSure},
        {"object Tools { fun String.toUrl() {} }\n",
         "import shop.Tools.toUrl\nfun go(s: String) { s.toUrl() }\n", kSure},
        {"fun String.shout() {}\n", "import shop.shout\nfun go(s: String) { s.shout() }\n", kSure},
        {"fun String.shout() {}\n", "import shop.*\nfun go(s: String) { s.shout() }\n", kSure},
        {"val String.loud: Int get() = 1\n", "import shop.loud\nfun go(s: String) = s.loud\n",
         kSure},
        // The one for the type, and one for what any value is.
        {"fun String.shout() {}\nfun Any.shout() {}\n",
         "import shop.shout\nfun go(s: String) { s.shout() }\n", kSure},
    });
}

// `java.io.File.delete()` is Java's, whatever extension of the name an import shows: which
// members a class has that is not here, nobody says but for the language's own.
TEST(KotlinLibraryExtension, IsTheOnlyOneWhereTheClassMayHaveAMemberOfTheName) {
    check({
        {kFile + "fun File.delete() {}\n",
         kFile + "import shop.delete\nfun go(f: File) { f.delete() }\n", kOnly},
        {kFile + kHash, kFile + "import shop.hash\nfun go(f: File) { f.hash() }\n", kOnly},
        {kFile + kHash, kFile + "import shop.hash\nfun go(f: File) = f.apply { hash() }\n", kOnly},
        {kFile + kHash, "import java.io.*\nimport shop.hash\nfun go(f: File) { f.hash() }\n",
         kOnly},
        {"fun <T> List<T>.reversed() {}\n",
         "import shop.reversed\nfun go(l: List<Int>) { l.reversed() }\n", kOnly},
        // A class here that is built on the one it is for.
        {"fun Closeable.shut() {}\n",
         "import shop.shut\nclass Box : Closeable\nfun go(b: Box) { b.shut() }\n", kOnly},
        // The language's own: what they have is known.
        {"fun Int.inv() = 1\n", "import shop.inv\nfun go(n: Int) { n.inv() }\n", kOnly},
        {"fun String.hashCode() = 1\n",
         "import shop.hashCode\nfun go(s: String) { s.hashCode() }\n", kOnly},
        {"val String.length get() = 1\n", "import shop.length\nfun go(s: String) = s.length\n",
         kOnly},
    });
}

TEST(KotlinLibraryExtension, IsTheOnlyOneWhereTheLibraryMayHaveOneToo) {
    check({
        // An argument: `String.startsWith(String)` is the library's.
        {"fun String.startsWith(c: Regex) = true\n",
         "import shop.startsWith\nfun go(s: String) { s.startsWith(\"a\") }\n", kOnly},
        {"fun File.delete(all: Boolean = false) {}\n",
         kFile + "import shop.delete\nfun go(f: File) { f.delete() }\n", kOnly},
        // The type is another: `String` is a `CharSequence`, but nothing here says so.
        {"fun CharSequence.loud() {}\n", "import shop.loud\nfun go(s: String) { s.loud() }\n",
         kOnly},
        // Of lists of one kind.
        {"fun List<Url>.sum() {}\n", "import shop.sum\nfun go(l: List<Int>) { l.sum() }\n", kOnly},
        // The type is not told, and an import names it.
        {"fun String.shout() {}\n", "import shop.shout\nfun go() { made().shout() }\n", kOnly},
        {"fun <T> T.also2() {}\n", "import shop.also2\nfun go(s: String) { s.also2() }\n", kOnly},
        // Something around the call may have one that comes first.
        {"fun String.shout() {}\n", "import shop.*\nfun go(s: String) { page { s.shout() } }\n",
         kSure},
        {"fun String.shout() {}\n",
         "import shop.*\nclass T : Base() { }\nfun go(s: String) = with(made()) { s.shout() }\n",
         kOnly},
    });
}

TEST(KotlinLibraryExtension, IsACandidateWhereAnotherMayBeMeant) {
    check({
        // A class has a member of the name.
        {"fun String.shout() {}\nclass Dog { fun shout() {} }\n",
         "import shop.shout\nfun go() { made().shout() }\n", "heuristic of 2, heuristic of 2"},
        // No import names it, and the type is another one.
        {"fun CharSequence.loud() {}\n", "import shop.*\nfun go(s: String) { s.loud() }\n", kMaybe},
        // No import shows it.
        {"fun String.shout() {}\n", "fun go(s: String) { s.shout() }\n", kMaybe},
        // Two files' `File` are two classes.
        {"import okio.File\n" + kHash, kFile + "import shop.*\nfun go(f: File) { f.hash() }\n",
         kMaybe},
        {"import okio.*\n" + kHash, kFile + "import shop.*\nfun go(f: File) { f.hash() }\n",
         kMaybe},
    });
}

// `String` is the language's own only where no import, and no path before it, says another.
TEST(KotlinLibraryExtension, ATypeNamedLikeTheLanguagesOwnIsALibrarys) {
    const std::string vendor = "import vendor.String\n";
    const std::string reset = "fun String.reset() {}\n";
    const std::string go = "import shop.reset\nfun go(s: String) { s.reset() }\n";
    const std::string bare = "import shop.reset\nfun go(s: String) = s.apply { reset() }\n";
    check({
        {vendor + reset, vendor + go, kOnly},
        {vendor + reset, vendor + bare, kOnly},
        {"import java.lang.String\n" + reset, "import java.lang.String\n" + go, kOnly},
        {"import vendor.Text as String\n" + reset, "import vendor.Text as String\n" + go, kOnly},
        {"fun vendor.String.reset() {}\n",
         "import shop.reset\nfun go(s: vendor.String) { s.reset() }\n", kOnly},
        // One of the two files says it alone, and the other may see it by a star.
        {vendor + reset, "import vendor.*\n" + go, kOnly},
        {"import vendor.*\n" + reset, vendor + go, kOnly},
        {"import kotlin.String\n" + reset, go, kSure},
        {reset, "import kotlin.String\n" + bare, kSure},
        {"fun kotlin.String.reset() {}\n", go, kSure},
        // They are two classes.
        {vendor + reset, "import shop.*\nfun go(s: String) { s.reset() }\n", kMaybe},
        {vendor + reset, bare, kMaybe},
        {kFile + kHash,
         "import okio.File\nimport shop.hash\nfun go(f: File) = f.apply { hash() }\n", kMaybe},
        // Written whole in one file, and imported in the other.
        {"fun java.io.File.hash() = 1\n",
         kFile + "import shop.hash\nfun go(f: File) = f.apply { hash() }\n", kOnly},
        // What a library's block runs on is written nowhere: no import is missing.
        {"import kotlinx.coroutines.CoroutineScope\nfun CoroutineScope.work() {}\n",
         "import shop.work\nfun go() = runBlocking { work() }\n", kOnly},
        // An object of a library around the call may show an extension of its own.
        {"fun Int.pad() {}\n",
         vendor + "import shop.*\nfun go(s: String, n: Int) = s.apply { n.pad() }\n", kOnly},
        {"fun Int.pad() {}\n", "import shop.*\nfun go(s: String, n: Int) = s.apply { n.pad() }\n",
         kSure},
    });
}

TEST(KotlinLibraryExtension, IsNoneWhereItCannotBeCalled) {
    check({
        {"fun Int.pad() {}\n", "import shop.*\nfun go(s: String) { s.pad() }\n", kNone},
        {"private fun String.shout() {}\n", "import shop.*\nfun go(s: String) { s.shout() }\n",
         kNone},
        {kUrl, "fun go(s: String) { s.toUrl() }\n", kNone},
    });
}

// `fun Url.Companion.of()` is called on the class: `Url.of()`.
TEST(KotlinCompanion, AnExtensionOfOneIsCalledOnTheClass) {
    const std::string url = "class Url { companion object }\nclass Uri { companion object }\n";
    const std::string of = url + "fun Url.Companion.of() {}\n";
    check({
        {of, "import shop.Url\nimport shop.of\nfun go() { Url.of() }\n", kSure},
        {of, "import shop.*\nfun go() { Url.of() }\n", kSure},
        {of + "fun Uri.Companion.of() {}\n", "import shop.*\nfun go() { Url.of() }\n", kSure},
        {of, "import shop.*\nfun go() { Uri.of() }\n", kNone},
        // A value of the name is no class.
        {of, "import shop.*\nclass Own\nfun go(Url: Own) { Url.of() }\n", kMaybe},
        {of, "import shop.Url\nfun go() { Url.of() }\n", kNone},
        // Its own comes first.
        {"class Url { companion object { fun of() {} } }\nfun Url.Companion.of() {}\n",
         "import shop.*\nfun go() { Url.of() }\n", kSure},
    });
}

// `Kind.Text.Plain` ends as the path of a type does, and is a value of one.
TEST(KotlinCapitals, AValueIsReachedThroughWhatHoldsIt) {
    const std::string kind =
        "class Kind(val a: String) {\n"
        "  object Text { val Plain: Kind = Kind(\"p\"); val Html = Kind(\"h\") }\n"
        "  fun open() {}\n"
        "  companion object { val Any = Kind(\"*\") }\n}\n"
        "fun Kind.with(n: Int) {}\n"
        "enum class Color { RED; fun label() = 1 }\n"
        "object Desk { val Main = Kind(\"m\") }\n";
    const std::string all = "import shop.*\n";
    for (const std::string on : {"Kind.Text.Plain", "Kind.Text.Html", "Kind.Any", "Desk.Main"}) {
        const auto found =
            edges({{"lib/Lib.kt", "package shop\n" + kind},
                   {"app/App.kt", "package app\n" + all + "fun open() { " + on +
                                      ".open() }\nfun ext() { " + on + ".with(1) }\n"}});
        EXPECT_NE(found.find("app/App.kt:open -calls[resolved]-> lib/Lib.kt:Kind.open\n"),
                  std::string::npos)
            << on << "\n"
            << found;
        EXPECT_NE(found.find("app/App.kt:ext -calls[resolved]-> lib/Lib.kt:Kind.with\n"),
                  std::string::npos)
            << on << "\n"
            << found;
    }
    const auto enums =
        edges({{"lib/Lib.kt", "package shop\n" + kind},
               {"app/App.kt", "package app\n" + all + "fun go() { Color.RED.label() }\n"},
               {"lib/Near.kt", "package shop\nfun near() { Color.RED.label() }\n"}});
    for (const std::string from : {"app/App.kt:go", "lib/Near.kt:near"}) {
        EXPECT_NE(enums.find(from + " -calls[resolved]-> lib/Lib.kt:Color.label\n"),
                  std::string::npos)
            << enums;
    }
}

// What a value has in a body of its own is meant before what its type declares.
TEST(KotlinCapitals, AValueHasTheMembersOfItsOwnBody) {
    const auto found = edges(
        {{"lib/Lib.kt",
          "package shop\ninterface Dns {\n  fun find()\n  fun stop() {}\n  companion object {\n"
          "    val SYSTEM: Dns = object : Dns { override fun find() {} }\n  }\n}\n"
          "enum class Mode { FAST { override fun run() {} }, SLOW;\n"
          "  open fun run() {}\n  fun end() {}\n}\n"},
         // Of a class in a class the type is not told, and the path says it.
         {"app/Near.kt", "package app\nclass Near {\n  fun go() { Kind.FAST.run() }\n"
                         "  enum class Kind { FAST { override fun run() {} }; open fun run() {} }\n"
                         "}\n"},
         {"app/App.kt", "package app\nimport shop.*\nfun a() { Dns.SYSTEM.find() }\n"
                        "fun b() { Dns.SYSTEM.stop() }\nfun c() { Mode.FAST.run() }\n"
                        "fun d() { Mode.FAST.end() }\nfun e() { Mode.SLOW.run() }\n"}});
    for (const std::string edge :
         {"a -calls[resolved]-> lib/Lib.kt:Dns.SYSTEM.find",
          "b -calls[resolved]-> lib/Lib.kt:Dns.stop",
          "c -calls[resolved]-> lib/Lib.kt:Mode.FAST.run",
          "d -calls[resolved]-> lib/Lib.kt:Mode.end", "e -calls[resolved]-> lib/Lib.kt:Mode.run"}) {
        EXPECT_NE(found.find("app/App.kt:" + edge + "\n"), std::string::npos) << edge << "\n"
                                                                              << found;
    }
    EXPECT_NE(found.find("Near.go -calls[resolved]-> app/Near.kt:Near.Kind.FAST.run\n"),
              std::string::npos)
        << found;
}

TEST(JavaCapitals, AValueIsReachedThroughWhatHoldsIt) {
    const auto found =
        edges({{"shop/Color.java",
                "package shop;\npublic enum Color { RED; public int label() { return 1; }\n"
                "  public static final Color BEST = RED; }\n"},
               {"shop/Desk.java",
                "package shop;\npublic class Desk { public static final Box MAIN = new Box();\n"
                "  public static class Box { public void open() {} } }\n"},
               {"app/Use.java",
                "package app;\nimport shop.Color;\nimport shop.Desk;\nclass Use {\n"
                "  void red() { Color.RED.label(); }\n  void best() { Color.BEST.label(); }\n"
                "  void box() { Desk.MAIN.open(); }\n}\n"}});
    const std::string label = " -calls[resolved]-> shop/Color.java:Color.label\n";
    EXPECT_NE(found.find("app/Use.java:Use.red" + label), std::string::npos) << found;
    EXPECT_NE(found.find("app/Use.java:Use.best" + label), std::string::npos) << found;
    EXPECT_NE(found.find("app/Use.java:Use.box -calls[resolved]-> shop/Desk.java:Desk.Box.open\n"),
              std::string::npos)
        << found;
}

// The receiver's file says which `File` it is, and a save of its imports is news to the callers.
TEST(KotlinLibraryExtension, ASaveOfItsImportsReachesTheCallers) {
    const Files files{
        {"lib/Lib.kt", "package shop\n" + kFile + kHash},
        {"app/App.kt", "package app\n" + kFile + "import shop.*\nfun go(f: File) { f.hash() }\n"}};
    for (const std::string from : {"okio.File", "okio.*"}) {
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, files);
        EXPECT_EQ(used(test::reference_edges(g)), kOnly) << test::reference_edges(g);
        test::feed(g, "lib/Lib.kt", "package shop\nimport " + from + "\n" + kHash);
        g.settle();
        EXPECT_EQ(used(test::reference_edges(g)), kMaybe) << from << test::reference_edges(g);
    }
}

// So is one of the imports of the file that says what a lambda runs on.
TEST(KotlinLibraryExtension, ASaveOfTheImportsOfItsObjectReachesTheCallers) {
    const std::string box = "fun box(block: String.() -> Unit) {}\n";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib/Lib.kt", "package shop\nfun String.shout() {}\n"},
                   {"src/Box.kt", "package shop\n" + box},
                   {"app/App.kt", "package app\nimport shop.*\nfun go() = box { shout() }\n"}});
    EXPECT_EQ(used(test::reference_edges(g)), kSure) << test::reference_edges(g);
    test::feed(g, "src/Box.kt", "package shop\nimport vendor.String\n" + box);
    g.settle();
    EXPECT_EQ(used(test::reference_edges(g)), kMaybe) << test::reference_edges(g);
}

} // namespace
