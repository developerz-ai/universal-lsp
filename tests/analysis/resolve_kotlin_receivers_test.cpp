// A bare name of Kotlin is looked for on what the lambdas around it run on, on the receiver
// of the function around it, on the classes around it. An extension is called bare only
// where one of those is of its type (`fun Headers.append()`): anywhere else it is a guess.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using Files = std::map<std::string, std::string>;

/// The uses out of `from`, any certainty, as lines without `from`; the types it names left out.
std::string uses(const Files& files, const std::string& from) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.starts_with(from + " -") && line.find(" -references[") == std::string::npos &&
            line.find(" -contains[") == std::string::npos) {
            out += line.substr(from.size() + 1) + "\n";
        }
    }
    return out;
}

bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

const std::string kHeaders = "package shop\n"
                             "class Headers\n"
                             "fun Headers.append(name: String, value: Int) {}\n";

TEST(KotlinReceivers, AnExtensionIsNotCalledWhereNothingIsOfItsType) {
    const auto found =
        uses({{"a.kt", kHeaders + "fun text() = buildString { append(\"x\") }\n"}}, "a.kt:text");
    EXPECT_FALSE(has(found, "-calls[")) << found;
    EXPECT_TRUE(has(found, "-calls_candidate[heuristic of 1]-> a.kt:Headers.append\n")) << found;
}

// The block may run on a builder that has an `append` too, whatever is around it.
TEST(KotlinReceivers, ABlockOfALibraryHidesWhatIsAroundIt) {
    const auto found =
        uses({{"a.kt", kHeaders + "fun Headers.text() = buildString { append(\"x\") }\n"}},
             "a.kt:Headers.text");
    EXPECT_FALSE(has(found, "-calls[")) << found;
}

TEST(KotlinReceivers, AnExtensionIsCalledOnTheReceiverAround) {
    const Files files{
        {"a.kt", kHeaders +
                     "open class Base : Closeable {\n"
                     "  fun Headers.inside() { append(\"x\", 1) }\n"
                     "}\n"
                     "class More : Headers2() { fun own() { fill() } }\n"
                     "open class Headers2\n"
                     "fun Headers2.fill() {}\n"
                     "fun Headers.twice() { append(\"x\", 1) }\n"
                     "fun Headers.each(all: List<Int>) { all.forEach { append(\"x\", it) } }\n"
                     "fun Headers.later() = launch { append(\"x\", 1) }\n"
                     "fun <T> T.log() {}\n"
                     "class Any2 { fun own() { log() } }\n"}};
    EXPECT_EQ(uses(files, "a.kt:Headers.twice"), "-calls[resolved]-> a.kt:Headers.append\n");
    EXPECT_EQ(uses(files, "a.kt:Headers.each"), "-calls[resolved]-> a.kt:Headers.append\n");
    EXPECT_EQ(uses(files, "a.kt:Headers.later"), "-calls[resolved]-> a.kt:Headers.append\n");
    EXPECT_EQ(uses(files, "a.kt:Base.inside"), "-calls[resolved]-> a.kt:Headers.append\n");
    EXPECT_EQ(uses(files, "a.kt:More.own"), "-calls[resolved]-> a.kt:Headers2.fill\n");
    EXPECT_EQ(uses(files, "a.kt:Any2.own"), "-calls[resolved]-> a.kt:log\n");
}

// `block: Box.() -> Unit`: what the lambda runs on, its members before anything outside.
TEST(KotlinReceivers, ALambdaRunsOnWhatTheFunctionSays) {
    const std::string box = "package shop\n"
                            "class Headers\n"
                            "open class Top { fun lift() {} }\n"
                            "class Box : Top() { fun put(name: String) {}\n  var size = 0 }\n"
                            "fun Headers.put(name: String, value: Int) {}\n"
                            "fun Box.pack() {}\n"
                            "fun lift() {}\n";
    for (const auto* block :
         {"fun box(n: Int = 0, block: Box.() -> Unit) = Box().block()\n",
          "fun box(block: suspend Box.() -> Unit) {}\n", "fun box(block: (Box.() -> Unit)?) {}\n",
          "typealias Fill = suspend Box.() -> Unit\nfun box(block: Fill) {}\n",
          "class Crate<T>\nfun box(block: @Dsl Box.(Crate<Int>) -> Unit = {}) {}\n"}) {
        const Files files{{"lib/box.kt", box + block},
                          {"a.kt", "package shop\n"
                                   "fun use() = box { put(\"x\") }\n"
                                   "fun more() = box { listOf(1).map { size = it } }\n"
                                   "fun ext() = box { pack() }\n"
                                   "fun up() = box { lift() }\n"}};
        const std::string of_box = "-calls[resolved]-> lib/box.kt:";
        EXPECT_TRUE(has(uses(files, "a.kt:use"), of_box + "Box.put\n")) << block;
        EXPECT_FALSE(has(uses(files, "a.kt:use"), "Headers.put")) << block;
        EXPECT_TRUE(has(uses(files, "a.kt:more"), "-writes[resolved]-> lib/box.kt:Box.size\n"))
            << block << uses(files, "a.kt:more");
        EXPECT_TRUE(has(uses(files, "a.kt:ext"), of_box + "Box.pack\n")) << block;
        EXPECT_TRUE(has(uses(files, "a.kt:up"), of_box + "Top.lift\n")) << block;
    }
}

TEST(KotlinReceivers, ALambdaInALambdaRunsOnItsOwn) {
    const Files files{{"lib.kt", "package shop\n"
                                 "class App\nclass Route\n"
                                 "class Call { fun reply() {} }\n"
                                 "typealias Handler = suspend Call.() -> Unit\n"
                                 "fun app(block: App.() -> Unit) {}\n"
                                 "fun App.routing(block: Route.() -> Unit) {}\n"
                                 "fun Route.on(path: String, body: Handler) {}\n"
                                 "fun Route.on(path: Int, body: Handler) {}\n"
                                 "fun Route.stop() {}\n"},
                      {"use.kt",
                       "package web\nimport shop.*\n"
                       "fun main() { app { routing { on(\"/\") { reply(); stop() } } } }\n"
                       "fun bare() { stop() }\n"}};
    const auto found = uses(files, "use.kt:main");
    for (const auto* each : {"app", "App.routing", "Call.reply", "Route.stop"}) {
        EXPECT_TRUE(has(found, std::string("-calls[resolved]-> lib.kt:") + each + "\n"))
            << each << "\n"
            << found;
    }
    EXPECT_TRUE(has(found, "-calls_candidate[heuristic of 2]-> lib.kt:Route.on")) << found;
    EXPECT_FALSE(has(uses(files, "use.kt:bare"), "-calls[")) << uses(files, "use.kt:bare");
}

TEST(KotlinReceivers, ApplyRunsOnTheValue) {
    const Files files{{"a.kt", "package shop\n"
                               "class Box { fun put() {} }\n"
                               "fun Box.pack() {}\n"
                               "class Desk { fun put() {}\n"
                               "  fun use(b: Box) = b.apply { put(); pack() }\n"
                               "  fun other(b: Box) = with(b) { pack() } }\n"}};
    const auto found = uses(files, "a.kt:Desk.use");
    EXPECT_TRUE(has(found, "-calls[resolved]-> a.kt:Box.put\n")) << found;
    EXPECT_FALSE(has(found, "Desk.put")) << found;
    EXPECT_TRUE(has(found, "-calls[resolved]-> a.kt:Box.pack\n")) << found;
    EXPECT_EQ(uses(files, "a.kt:Desk.other"), "-calls[resolved]-> a.kt:Box.pack\n");
}

/// What `undock()` in `body` is: of class Till or Desk, or the file's own function.
std::string undocked(const std::string& body) {
    const auto found = uses({{"a.kt", "package shop\n"
                                      "class Till { fun undock() {} }\n"
                                      "fun undock() {}\n"
                                      "class Desk { fun undock() {} }\n"
                                      "fun top(t: Till, s: String, p: lib.Pier) = " +
                                          body + "\n"}},
                            "a.kt:top");
    std::string out;
    for (const std::string each : {"Till.undock", "Desk.undock", "undock"}) {
        if (has(found, "-calls[resolved]-> a.kt:" + each + "\n")) {
            out += each + " ";
        } else if (has(found, "-> a.kt:" + each + "\n")) {
            out += each + "? ";
        }
    }
    return out;
}

TEST(KotlinReceivers, ABlockRunsOnWhatItsCallIsGiven) {
    for (const auto* body : {"with(t) { undock() }", "t.run { undock() }", "t.apply { undock() }",
                             "with(t) { listOf(1).map { undock() } }"}) {
        EXPECT_EQ(undocked(body), "Till.undock ") << body;
    }
    // On a value that has none, on nothing, and given a value that it does not run on.
    for (const auto* body : {"with(s) { undock() }", "run { undock() }", "t.let { undock() }"}) {
        EXPECT_EQ(undocked(body), "undock ") << body;
    }
    // Whatever that is: a member of any class, or the function that needs none.
    for (const auto* body : {"with(p.crane) { undock() }", "p.crane.run { undock() }"}) {
        EXPECT_EQ(undocked(body), "Till.undock? Desk.undock? undock? ") << body;
    }
}

// `Companion.open()`, and that of a companion that has a name: its members are its class's.
TEST(KotlinReceivers, ACompanionIsNamedInItsClass) {
    const Files files{{"a.kt", "package shop\n"
                               "class Till {\n  fun open() {}\n"
                               "  fun own() = Companion.open(\"x\")\n"
                               "  companion object { fun open(s: String) {} }\n}\n"
                               "class Desk {\n  fun own() = Factory.make()\n"
                               "  companion object Factory { fun make() {} }\n}\n"}};
    EXPECT_EQ(uses(files, "a.kt:Till.own"), "-calls[resolved]-> a.kt:Till.open\n");
    EXPECT_EQ(uses(files, "a.kt:Desk.own"), "-calls_candidate[heuristic of 1]-> a.kt:Desk.make\n");
}

TEST(KotlinReceivers, AnObjectOfNoNameIsAReceiver) {
    const Files files{{"a.kt", "package shop\n"
                               "interface Port\n"
                               "fun Port.open() {}\n"
                               "fun port() = object : Port { fun start() { open() } }\n"
                               "val twice = fun Port.() { open() }\n"
                               "fun run2() { fun Port.local() { open() } }\n"}};
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::size_t certain = 0;
    for (const auto& line : g.dump_edges()) {
        certain += has(line, "-calls[resolved]-> a.kt:Port.open") ? 1U : 0U;
        EXPECT_FALSE(has(line, "-calls_candidate")) << line;
    }
    EXPECT_EQ(certain, 3U) << test::reference_edges(g);
}

// Each block is asked of the ones around it: no deeper a stack, and no answer lost at the top.
TEST(KotlinReceivers, BlocksMayNestDeeply) {
    constexpr int kDeep = 3000;
    std::string deep = "fun use() = box {\nput()\n"; // on lines: one alone is a minified file
    for (int i = 0; i < kDeep; ++i) {
        deep += "box {\n";
    }
    deep += "put()\n";
    for (int i = 0; i <= kDeep; ++i) {
        deep += "}\n";
    }
    const Files files{{"a.kt", "package shop\nclass Box { fun put() {} }\n"
                               "fun box(block: Box.() -> Unit) {}\n" +
                                   deep}};
    EXPECT_TRUE(has(uses(files, "a.kt:use"), "-calls[resolved]-> a.kt:Box.put\n"));
}

// The value on its left is what an infix function is called on.
TEST(KotlinReceivers, AnInfixCallHasItsReceiver) {
    const Files files{{"a.kt", "package shop\n"
                               "infix fun Int.has(flag: Int) = true\n"
                               "fun use(n: Int) = n has 4\n"}};
    EXPECT_EQ(uses(files, "a.kt:use"), "-calls[resolved]-> a.kt:Int.has\n");
}

// `connector { port = 2 }` sets the connector's, never `val Conf.port` of another file.
TEST(KotlinReceivers, AValIsNeverWritten) {
    const std::string conf = "package shop\n"
                             "class Conf\n"
                             "val Conf.port: Int get() = 1\n"
                             "val name = \"a\"\n"
                             "class Conn { var port = 0 }\n"
                             "class Late { val id: Int\n  init { id = 1 } }\n";
    const Files known{{"lib.kt", conf + "fun conn(block: Conn.() -> Unit) = Conn().block()\n"},
                      {"a.kt", "package shop\nfun use() = conn { port = 2 }\n"}};
    EXPECT_TRUE(has(uses(known, "a.kt:use"), "-writes[resolved]-> lib.kt:Conn.port\n"))
        << uses(known, "a.kt:use");
    const Files unknown{{"lib.kt", conf},
                        {"a.kt", "package shop\nfun use() = conn { port = 2; name = \"b\" }\n"}};
    EXPECT_FALSE(has(uses(unknown, "a.kt:use"), "-writes")) << uses(unknown, "a.kt:use");
    EXPECT_TRUE(has(uses(known, "lib.kt:Late"), "-writes[resolved]-> lib.kt:Late.id\n"))
        << uses(known, "lib.kt:Late");
}

TEST(KotlinReceivers, AnExtensionPropertyIsReadOnItsType) {
    const Files files{{"a.kt", "package shop\n"
                               "class Conf { fun own() = port }\n"
                               "val Conf.port: Int get() = 1\n"
                               "fun Conf.far() = port + 1\n"
                               "fun near(c: Conf) = c.port\n"
                               "fun none() = port\n"}};
    for (const auto* from : {"a.kt:Conf.own", "a.kt:Conf.far", "a.kt:near"}) {
        EXPECT_EQ(uses(files, from), "-reads[resolved]-> a.kt:Conf.port\n") << from;
    }
    EXPECT_FALSE(has(uses(files, "a.kt:none"), "-reads[")) << uses(files, "a.kt:none");
}

// docs/analysis/known-limits.md: a guess, or nothing, where Kotlin knows.
TEST(KotlinReceivers, PinnedSomeBlocksDoNotSayWhatTheyRunOn) {
    const std::string box = "package shop\n"
                            "class Box { fun put() {} }\n"
                            "class Crate(block: Box.() -> Unit)\n"
                            "fun Box.pack() {}\n"
                            "fun box(block: Box.() -> Unit) {}\n"
                            "fun <B> install(of: B, block: B.() -> Unit) {}\n";
    const std::string guess = "-calls_candidate[heuristic of 1]-> a.kt:Box.put\n";
    for (const auto& [use, put] : std::map<std::string, std::string>{
             {"fun use(b: Box) = install(b) { put(); pack() }\n", guess},
             {"fun use() = Crate { put(); pack() }\n", ""},
             {"fun use() = box({ put(); pack() })\n", ""}}) {
        const auto found = uses({{"a.kt", box + use}}, "a.kt:use");
        EXPECT_EQ(has(found, "Box.put"), !put.empty()) << use << found;
        EXPECT_TRUE(has(found, put)) << use << found;
        EXPECT_TRUE(has(found, "-calls_candidate[heuristic of 1]-> a.kt:Box.pack\n"))
            << use << found;
    }
    const auto other = uses({{"a.kt", "package shop\ninfix fun Byte.has(n: Int) = true\n"
                                      "fun use(n: Int) = n has 4\n"}},
                            "a.kt:use");
    EXPECT_EQ(other, "-calls[resolved]-> a.kt:Byte.has\n");
}

// ---- extensions of generic and nested types ---------------------------------

TEST(KotlinReceivers, AnExtensionOfAGenericOrNestedTypeKeepsItsReceiver) {
    const auto f = test::extract("kotlin", "fun List<Id>.cancel() {}\n"
                                           "fun Outer.Tok.isOld() {}\n"
                                           "fun <T : Any> Box<T>.open() {}\n"
                                           "fun <K, V> Map.Entry<K, V>?.pair() {}\n"
                                           "fun <A, T> T.same() {}\n"
                                           "fun <T> (() -> T).twice() {}\n"
                                           "val <T> Box<T>.size: Int get() = 1\n");
    ASSERT_EQ(f.defs.size(), 7U);
    const std::map<std::string, std::string> receivers{{"List.cancel", "List"},
                                                       {"Outer.Tok.isOld", "Outer.Tok"},
                                                       {"Box.open", "Box"},
                                                       {"Map.Entry.pair", "Map.Entry"},
                                                       {"same", ""},
                                                       {"twice", ""},
                                                       {"Box.size", "Box"}};
    for (const auto& [name, receiver] : receivers) {
        const auto d = test::find_def(f, name);
        ASSERT_NE(d, extract::kNone) << name;
        EXPECT_EQ(f.receiver_of(d), receiver) << name;
        EXPECT_NE(f.defs.modifiers[d] & extract::modifier::receiver, 0U) << name;
    }
}

// A member comes before an extension. What a class has is known where all it is built on is here,
// and of the language's own types.
TEST(KotlinReceivers, WhatIsNotHereMayHaveAMemberOfTheName) {
    const Files files{{"a.kt", "import java.io.File\n"
                               "fun File.delete() {}\n"
                               "fun File.wipe() { delete() }\n"
                               "fun wipe(f: File) = f.apply { delete() }\n"
                               "class Box : Closeable { fun own() { shut() } }\n"
                               "fun Box.shut() {}\n"
                               "fun Box.twice() { shut() }\n"
                               "open class Base\n"
                               "class Closed : Base() { fun own() { fold() } }\n"
                               "fun Closed.fold() {}\n"
                               "fun String.shout() {}\n"
                               "fun String.twice() { shout() }\n"
                               "fun String.hashCode() = 1\n"
                               "fun String.hashed() = hashCode()\n"}};
    for (const std::string from : {"File.wipe", "wipe"}) {
        EXPECT_TRUE(has(uses(files, "a.kt:" + from), "-calls[name_unique]-> a.kt:File.delete\n"))
            << from << uses(files, "a.kt:" + from);
    }
    EXPECT_EQ(uses(files, "a.kt:Box.own"), "-calls[name_unique]-> a.kt:Box.shut\n");
    EXPECT_EQ(uses(files, "a.kt:Box.twice"), "-calls[name_unique]-> a.kt:Box.shut\n");
    EXPECT_EQ(uses(files, "a.kt:Closed.own"), "-calls[resolved]-> a.kt:Closed.fold\n");
    EXPECT_EQ(uses(files, "a.kt:String.twice"), "-calls[resolved]-> a.kt:String.shout\n");
    EXPECT_EQ(uses(files, "a.kt:String.hashed"), "-calls[name_unique]-> a.kt:String.hashCode\n");
}

// An import names an extension without its receiver, which may be a library's type.
TEST(KotlinReceivers, AnExtensionIsImportedByItsName) {
    const Files files{{"kb/lib/V.kt", "package kb.lib\n"
                                      "val Project.libs: Int get() = 1\n"
                                      "fun Project.setup() {}\n"
                                      "fun Other.setup() {}\n"},
                      {"kb/use/J.kt", "package kb.use\n"
                                      "import kb.lib.libs\n"
                                      "import kb.lib.setup\n"
                                      "fun Project.go() { setup(); println(libs) }\n"
                                      "fun away() { setup(); println(libs) }\n"}};
    // The library's `Project` may have a `setup()` of its own.
    EXPECT_EQ(uses(files, "kb/use/J.kt:Project.go"),
              "-calls[name_unique]-> kb/lib/V.kt:Project.setup\n"
              "-reads[name_unique]-> kb/lib/V.kt:Project.libs\n");
    const auto away = uses(files, "kb/use/J.kt:away");
    EXPECT_FALSE(has(away, "[resolved]")) << away;
}

TEST(KotlinReceivers, SuchAnExtensionIsCalledOnAValueOfTheType) {
    const Files files{{"a.kt", "package shop\n"
                               "class Id(val t: Int)\n"
                               "class Box<T>\n"
                               "class Outer { class Tok }\n"
                               "private fun List<Id>.cancelAll(cause: Int) {}\n"
                               "private fun Outer.Tok.isOld(now: Int) = true\n"
                               "fun <T> Box<T>.open() {}\n"
                               "fun list(l: List<Id>) { l.cancelAll(1) }\n"
                               "fun tok(o: Outer.Tok) { o.isOld(3) }\n"
                               "fun box(b: Box<Int>) { b.open() }\n"}};
    EXPECT_TRUE(has(uses(files, "a.kt:list"), "-> a.kt:List.cancelAll\n"))
        << uses(files, "a.kt:list");
    EXPECT_TRUE(has(uses(files, "a.kt:tok"), "-> a.kt:Outer.Tok.isOld\n"))
        << uses(files, "a.kt:tok");
    EXPECT_EQ(uses(files, "a.kt:box"), "-calls[resolved]-> a.kt:Box.open\n");
}

} // namespace
