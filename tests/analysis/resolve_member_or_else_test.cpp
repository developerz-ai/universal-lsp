// A receiver whose type another file decides: what its member of that name
// gives, or, where the type has none, what the language says instead. And what
// the type engine tells the resolver of types that may be null.
#include "project.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using Files = std::map<std::string, std::string>;

/// The edges out of `from`, as lines.
std::string calls(const Files& files, const std::string& from) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.starts_with(from + " -calls")) {
            out += line.substr(from.size() + 1) + "\n";
        }
    }
    return out;
}

/// Whether one of the edges is a resolved call of some `hit`.
bool proves_hit(const std::string& edges) {
    for (std::size_t at = 0; (at = edges.find("-calls[resolved]-> ", at)) != std::string::npos;
         ++at) {
        const auto end = edges.find('\n', at);
        if (edges.substr(0, end).ends_with(".hit")) {
            return true;
        }
    }
    return false;
}

/// Whether one of the edges claims a call of `target` (a suffix): any
/// `-calls[`, heuristic included. Only a `-calls_candidate[` claims nothing.
bool claims(const std::string& edges, std::string_view target) {
    std::size_t at = 0;
    for (auto end = edges.find('\n'); end != std::string::npos;
         at = end + 1, end = edges.find('\n', at)) {
        const auto line = std::string_view(edges).substr(at, end - at);
        if (line.starts_with("-calls[") && line.ends_with(target)) {
            return true;
        }
    }
    return false;
}

TEST(MemberOrElse, AScopeFunctionOfAnotherFilesType) {
    const Files kotlin{{"Lib.kt", "class B { fun hit() {} }\n"
                                  "class A { fun apply(block: () -> Unit): B = B()\n"
                                  "  fun hit() {} }\n"
                                  "class C { fun hit() {} }\n"},
                       {"App.kt", "fun own(a: A) { a.apply { }.hit() }\n"
                                  "fun standard(c: C) { c.apply { }.hit() }\n"}};
    // A's own `apply` is meant only if it takes the lambda: not compared, unknown.
    EXPECT_FALSE(claims(calls(kotlin, "App.kt:own"), ".hit")) << calls(kotlin, "App.kt:own");
    EXPECT_NE(calls(kotlin, "App.kt:standard").find("-calls[resolved]-> Lib.kt:C.hit\n"),
              std::string::npos)
        << calls(kotlin, "App.kt:standard");
    const Files ruby{{"lib.rb", "class B\n  def hit = 1\nend\nclass A\n  def tap = B.new\n"
                                "  def hit = 1\nend\nclass C\n  def hit = 1\nend\n"},
                     {"app.rb", "def own = A.new.tap { 1 }.hit\n"
                                "def standard = C.new.tap { 1 }.hit\n"}};
    // Every edge, exactly: `own` reaches B's `hit` and never A's; `standard`,
    // with no `tap` of C's, C's (the only class called C proves it).
    EXPECT_EQ(calls(ruby, "app.rb:own"),
              "-calls[name_unique]-> lib.rb:A::tap\n-calls[resolved]-> lib.rb:B::hit\n");
    EXPECT_EQ(calls(ruby, "app.rb:standard"), "-calls[name_unique]-> lib.rb:C::hit\n"
                                              "-calls_candidate[heuristic of 1]-> lib.rb:A::tap\n");
}

// One rule, whatever an extension's file, visibility or imports: an `apply` a C
// may take (of C, of a base, of a receiver no class here is called, generic, or
// written in a class) leaves the standard one unproven. A function of no
// receiver, or one of a class C is proven not to be, leaves it certain.
TEST(MemberOrElse, AnApplyNoReceiverTakesLeavesTheStandardOne) {
    const Files files{{"Lib.kt", "class B { fun hit() {} }\nclass C { fun hit() {} }\n"
                                 "class D { fun hit() {} }\n"},
                      {"Other.kt", "fun apply() {}\n"
                                   "fun D.apply(block: () -> Unit): B = B()\n"},
                      {"App.kt", "fun standard(c: C) { c.apply { }.hit() }\n"}};
    EXPECT_NE(calls(files, "App.kt:standard").find("-calls[resolved]-> Lib.kt:C.hit\n"),
              std::string::npos)
        << calls(files, "App.kt:standard");
    for (const auto* ext : {"fun Any.apply(block: () -> Unit): B = B()\n",
                            "fun <T> T.apply(block: () -> Unit): B = B()\n",
                            "class Tools { fun C.apply(block: () -> Unit): B = B() }\n",
                            "class C2 { fun C.apply(block: () -> Unit): B = B()\n"
                            "  fun standard(c: C) { c.apply { }.hit() } }\n"}) {
        auto taken = files;
        taken["Other.kt"] = ext;
        const auto from =
            taken["Other.kt"].starts_with("class C2") ? "Other.kt:C2.standard" : "App.kt:standard";
        EXPECT_FALSE(claims(calls(taken, from), ".hit")) << ext << calls(taken, from);
    }
    // A private one is its file's.
    auto hidden = files;
    hidden["Other.kt"] = "private fun C.apply(block: () -> Unit): B = B()\n";
    EXPECT_TRUE(claims(calls(hidden, "App.kt:standard"), "C.hit"));
    hidden["App.kt"] += hidden["Other.kt"];
    EXPECT_FALSE(claims(calls(hidden, "App.kt:standard"), ".hit"));
    // Typed where `make` is declared, the value may take the caller's own extension.
    const Files made{{"Lib.kt", "class B { fun hit() {} }\nclass C { fun hit() {} }\n"
                                "fun make(): C = C()\n"},
                     {"App.kt", "fun C.apply(block: () -> Unit): B = B()\n"
                                "fun g() { make().apply { }.hit() }\n"}};
    EXPECT_FALSE(claims(calls(made, "App.kt:g"), ".hit")) << calls(made, "App.kt:g");
}

// A member of a base, and an extension of the value's own class in another
// file: the extension is checked against the value's hierarchy, not the
// member's class. Both are candidates, neither certain.
TEST(MemberOrElse, AnExtensionOfTheValuesClassBesideAnInheritedMember) {
    const Files files{{"Lib.kt", "open class Base { fun hit() {} }\nclass Derived : Base()\n"},
                      {"Ext.kt", "fun Derived?.hit() {}\n"},
                      {"App.kt", "fun f(x: Derived?) { x.hit() }\n"}};
    const auto found = calls(files, "App.kt:f");
    EXPECT_FALSE(claims(found, ".hit")) << found;
    for (const auto* target : {" Lib.kt:Base.hit\n", " Ext.kt:Derived.hit\n"}) {
        EXPECT_NE(found.find(std::string("-calls_candidate[heuristic of 2]->") + target),
                  std::string::npos)
            << found;
    }
}

/// The work one caller adds to `files`, with `n` extension files beside them.
std::uint64_t caller_work(const Files& files, const std::string& extension, int n) {
    auto all = files;
    for (int i = 0; i < n; ++i) {
        all["e" + std::to_string(i) + ".kt"] = "package e" + std::to_string(i) + "\n" + extension;
    }
    CodeGraph without{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(without, all);
    all["App.kt"] = "fun f(c: C) { c.hit()\n  c.apply { }.hit() }\n";
    CodeGraph with{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(with, all);
    return with.resolver().stats().candidates_examined -
           without.resolver().stats().candidates_examined;
}

// Whether one may apply stops at the first; the candidates stop one past the
// cap; extensions of a receiver the value cannot be are never looked at.
TEST(MemberOrElse, ExtensionsAreAskedForBoundedWork) {
    const Files lib{{"Lib.kt", "class C { fun hit() {} }\nclass D\n"}};
    for (const auto* extension : {"fun Any.apply(block: () -> Unit) {}\n", "fun C.hit() {}\n",
                                  "fun D.apply(block: () -> Unit) {}\n"}) {
        EXPECT_EQ(caller_work(lib, extension, 400), caller_work(lib, extension, 200)) << extension;
    }
}

// `import p.C as Alias`: a value of `Alias` is a C, which `fun C.apply` takes.
TEST(MemberOrElse, AnAliasedTypeTakesItsClasssExtensions) {
    const Files files{{"p/Lib.kt", "package p\nclass B { fun hit() {} }\nclass C { fun hit() {} }\n"
                                   "fun C.apply(block: () -> Unit): B = B()\n"},
                      {"App.kt", "import p.C as Alias\nimport p.apply\n"
                                 "fun f(x: Alias) { x.apply { }.hit() }\n"}};
    EXPECT_FALSE(claims(calls(files, "App.kt:f"), ".hit")) << calls(files, "App.kt:f");
}

// Kotlin picks between a member, an extension and the standard scope function
// by the arguments, which a read does not compare: the standard one is proof
// only where the type has no member and the file no extension of that name.
TEST(MemberOrElse, AScopeFunctionTheTypeMayOverload) {
    const Files files{{"Lib.kt", "class B { fun hit() {} }\n"
                                 "class A { fun apply(n: Int): B = B()\n"
                                 "  fun hit() {} }\n"
                                 "class C { fun hit() {} }\n"
                                 "class D { fun apply(n: Int): B = B()\n"
                                 "  fun hit() {} }\n"
                                 "fun local(d: D) { d.apply { }.hit() }\n"},
                      {"App.kt", "fun C.apply(block: () -> Unit): B = B()\n"
                                 "fun own(a: A) { a.apply { }.hit() }\n"
                                 "fun extended(c: C) { c.apply { }.hit() }\n"}};
    const Files elsewhere{{"Lib.kt", "class B { fun hit() {} }\nclass C { fun hit() {} }\n"},
                          {"Ext.kt", "fun C.apply(block: () -> Unit): B = B()\n"
                                     "fun D.apply(block: () -> Unit): B = B()\n"},
                          {"App.kt", "class D { fun hit() {} }\n"
                                     "fun foreign(c: C) { c.apply { }.hit() }\n"
                                     "fun local(d: D) { d.apply { }.hit() }\n"}};
    for (const auto* from : {"App.kt:foreign", "App.kt:local"}) {
        EXPECT_FALSE(claims(calls(elsewhere, from), ".hit")) << from << "\n"
                                                             << calls(elsewhere, from);
    }
    auto standard = elsewhere;
    standard.erase("Ext.kt");
    for (const auto* from : {"App.kt:foreign", "App.kt:local"}) {
        EXPECT_TRUE(proves_hit(calls(standard, from))) << from << "\n" << calls(standard, from);
    }
    for (const auto* from : {"App.kt:own", "App.kt:extended", "Lib.kt:local"}) {
        EXPECT_FALSE(claims(calls(files, from), ".hit")) << from << "\n" << calls(files, from);
    }
}

// `x.hit()` on a `Shelf?` is the extension's: Shelf's member takes no null.
TEST(MemberOrElse, ANullableReceiverMayMeanTheNullableExtension) {
    const Files files{{"App.kt", "class Shelf { fun hit() {} }\n"
                                 "fun Shelf?.hit() {}\n"
                                 "fun f(x: Shelf?) { x.hit() }\n"}};
    EXPECT_FALSE(claims(calls(files, "App.kt:f"), " App.kt:Shelf.hit")) << calls(files, "App.kt:f");
    // The extension is the answer the call may have, never dropped: of the
    // caller's file, or of another.
    for (const auto* ext : {"App.kt", "Ext.kt"}) {
        Files apart{{"Lib.kt", "class Shelf { fun hit() {} }\n"},
                    {"App.kt", "fun f(x: Shelf?) { x.hit() }\n"}};
        apart[ext] = "fun Shelf?.hit() {}\n" + apart[ext];
        EXPECT_NE(
            calls(apart, "App.kt:f")
                .find(std::string("-calls_candidate[heuristic of 2]-> ") + ext + ":Shelf.hit\n"),
            std::string::npos)
            << calls(apart, "App.kt:f");
    }
    // Declared in the body, after the class: still the one a `Shelf?` reaches.
    const Files local{{"App.kt", "class B { fun go() {} }\n"
                                 "class Shelf { fun hit(): Shelf = Shelf()\n  fun go() {} }\n"
                                 "fun f(x: Shelf?) { fun Shelf?.hit(): B = B()\n"
                                 "  val y = x.hit()\n  y.go() }\n"}};
    for (const auto* target : {" App.kt:Shelf.hit", " App.kt:Shelf.go"}) {
        EXPECT_FALSE(claims(calls(local, "App.kt:f"), target)) << calls(local, "App.kt:f");
    }
}

TEST(MemberOrElse, AHeaderParameterComesAfterWhatTheBaseHas) {
    const Files files{{"Lib.cs", "public interface IStore { void Put(); }\n"
                                 "public class Cache { public void Put() {} }\n"
                                 "public interface IRepo { }\n"
                                 "public class Base { public Cache store; }\n"},
                      {"App.cs",
                       "class Repo(IStore store) : IRepo { void Own() { store.Put(); } }\n"
                       "class Shop(IStore store) : Base { void Own() { store.Put(); } }\n"}};
    EXPECT_EQ(calls(files, "App.cs:Repo.Own"), "-calls[resolved]-> Lib.cs:IStore.Put\n");
    EXPECT_EQ(calls(files, "App.cs:Shop.Own").find("IStore.Put"), std::string::npos)
        << calls(files, "App.cs:Shop.Own");
}

TEST(MemberOrElse, ATypeThatMayBeNullIsStillThatType) {
    const Files php{
        {"Store.php", "<?php\nnamespace Shop;\nclass Store { public function get() {} }\n"},
        {"Repo.php",
         "<?php\nnamespace Shop;\nclass Repo { public function find(): ?Store { return null; }\n"
         "  public ?Store $held = null; }\n"},
        {"App.php", "<?php\nnamespace Shop;\nclass App { public function run(Repo $r) {\n"
                    "  $r->find()->get(); }\n"
                    "  public function maybe(?Repo $r) { $r?->held?->get(); } }\n"}};
    EXPECT_NE(calls(php, "App.php:Shop\\App::run").find("[resolved]-> Store.php:Shop\\Store::get"),
              std::string::npos)
        << calls(php, "App.php:Shop\\App::run");
    EXPECT_NE(
        calls(php, "App.php:Shop\\App::maybe").find("[resolved]-> Store.php:Shop\\Store::get"),
        std::string::npos)
        << calls(php, "App.php:Shop\\App::maybe");
}

TEST(MemberOrElse, AnExtensionOfOneClassIsNoProofInAnother) {
    const Files files{{"App.kt", "class Store { fun hit() {} }\nclass Cache { fun hit() {} }\n"
                                 "class Repo\n"
                                 "class Tools { fun Repo.find(): Store = Store()\n"
                                 "  fun inside(r: Repo) { r.find().hit() } }\n"
                                 "class Other { fun outside(r: Repo) { r.find().hit() } }\n"}};
    EXPECT_NE(calls(files, "App.kt:Tools.inside").find("[resolved]-> App.kt:Store.hit"),
              std::string::npos)
        << calls(files, "App.kt:Tools.inside");
    EXPECT_FALSE(claims(calls(files, "App.kt:Other.outside"), " App.kt:Store.hit"))
        << calls(files, "App.kt:Other.outside");
}

} // namespace
