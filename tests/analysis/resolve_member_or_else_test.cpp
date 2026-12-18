// A receiver whose type another file decides: what its member of that name
// gives, or, where the type has none, what the language says instead. And what
// the type engine tells the resolver of types that may be null.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using Files = std::map<std::string, std::string>;

/// The edges out of `from`, as lines.
std::string calls(const Files& files, const std::string& from) {
    CodeGraph g;
    test::load(g, files);
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.starts_with(from + " -calls")) {
            out += line.substr(from.size() + 1) + "\n";
        }
    }
    return out;
}

TEST(MemberOrElse, AScopeFunctionOfAnotherFilesType) {
    const Files kotlin{{"Lib.kt", "class B { fun hit() {} }\n"
                                  "class A { fun apply(block: () -> Unit): B = B()\n"
                                  "  fun hit() {} }\n"
                                  "class C { fun hit() {} }\n"},
                       {"App.kt", "fun own(a: A) { a.apply { }.hit() }\n"
                                  "fun standard(c: C) { c.apply { }.hit() }\n"}};
    EXPECT_NE(calls(kotlin, "App.kt:own").find("-calls[resolved]-> Lib.kt:B.hit\n"),
              std::string::npos)
        << calls(kotlin, "App.kt:own");
    EXPECT_EQ(calls(kotlin, "App.kt:own").find("Lib.kt:A.hit"), std::string::npos);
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
    EXPECT_NE(calls(php, "App.php:Shop::App::run").find("[resolved]-> Store.php:Shop::Store::get"),
              std::string::npos)
        << calls(php, "App.php:Shop::App::run");
    EXPECT_NE(
        calls(php, "App.php:Shop::App::maybe").find("[resolved]-> Store.php:Shop::Store::get"),
        std::string::npos)
        << calls(php, "App.php:Shop::App::maybe");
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
    EXPECT_EQ(calls(files, "App.kt:Other.outside").find("[resolved]-> App.kt:Store.hit"),
              std::string::npos)
        << calls(files, "App.kt:Other.outside");
}

} // namespace
