// A Kotlin extension (`fun Store.shout()`) is a member of its receiver's class,
// as a Swift extension's members are: `s.shout()` on a Store reaches it from any
// file. Its receiver is resolved where the extension is written, so a class of
// the same name elsewhere never takes it, and a member of that name the class
// declares or inherits is never hidden by it.
#include "process_cpu.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using Files = std::map<std::string, std::string>;

/// The call edges out of `from`, any certainty, as lines.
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

const std::string kStore = "package shop\nclass Store { fun get() {} }\n";

TEST(KotlinExtensionMembers, OneDefinitionOwnedByItsReceiver) {
    const auto f = test::extract("kotlin", "fun Store.shout() {}\nfun Store?.hush() {}\n"
                                           "fun <T> T.same(): T = this\n");
    ASSERT_EQ(f.defs.size(), 3U) << "tags.scm and facts.scm name one node: one definition";
    for (const auto* q : {"Store.shout", "Store.hush", "same"}) {
        const auto d = test::find_def(f, q);
        ASSERT_NE(d, extract::kNone) << q;
        EXPECT_EQ(f.defs.kind[d], extract::DefKind::function) << q;
        EXPECT_EQ(f.defs.parent[d], extract::kNone) << q;
    }
}

TEST(KotlinExtensionMembers, ACallOnTheReceiverReachesItInAnotherFile) {
    const Files files{{"shop/Store.kt", kStore},
                      {"shop/Ext.kt", "package shop\nfun Store.shout() {}\n"},
                      {"shop/App.kt", "package shop\nfun f(s: Store) { s.shout() }\n"
                                      "fun g() { val s = Store()\n  s.shout() }\n"}};
    EXPECT_EQ(calls(files, "shop/App.kt:f"), "-calls[resolved]-> shop/Ext.kt:Store.shout\n");
    EXPECT_NE(calls(files, "shop/App.kt:g").find("-calls[resolved]-> shop/Ext.kt:Store.shout\n"),
              std::string::npos)
        << calls(files, "shop/App.kt:g");
    // `relations Store` lists it: the extension names its receiver.
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    EXPECT_NE(test::reference_edges(g).find(
                  "shop/Ext.kt:Store.shout -references[resolved]-> shop/Store.kt:Store\n"),
              std::string::npos)
        << test::reference_edges(g);
}

TEST(KotlinExtensionMembers, ANullableReceiverIsTheClasss) {
    const Files files{{"shop/Store.kt", kStore},
                      {"shop/Ext.kt", "package shop\nfun Store?.shout() {}\n"},
                      {"shop/App.kt", "package shop\nfun f(s: Store) { s.shout() }\n"}};
    EXPECT_EQ(calls(files, "shop/App.kt:f"), "-calls[resolved]-> shop/Ext.kt:Store.shout\n");
}

TEST(KotlinExtensionMembers, AGenericReceiverStaysAFreeFunction) {
    const Files files{{"shop/Store.kt", kStore},
                      {"shop/Ext.kt", "package shop\nfun <T> T.shout() {}\n"},
                      {"shop/App.kt", "package shop\nfun f(s: Store) { s.shout() }\n"}};
    const auto found = calls(files, "shop/App.kt:f");
    EXPECT_EQ(found.find("-calls["), std::string::npos) << found;
    EXPECT_NE(found.find("shop/Ext.kt:shout\n"), std::string::npos) << found;
}

TEST(KotlinExtensionMembers, AnImportedOrAliasedReceiverIsTheClassItNames) {
    for (const auto* ext : {"package ext\nimport shop.Store\nfun Store.shout() {}\n",
                            "package ext\nimport shop.Store as Shop\nfun Shop.shout() {}\n"}) {
        const Files files{{"shop/Store.kt", kStore},
                          {"ext/Ext.kt", ext},
                          {"app/App.kt", "package app\nimport shop.Store\nimport ext.shout\n"
                                         "fun f(s: Store) { s.shout() }\n"}};
        const auto found = calls(files, "app/App.kt:f");
        EXPECT_EQ(found.find("-calls[resolved]-> ext/Ext.kt:"), 0U) << ext << found;
        EXPECT_EQ(found.find('\n'), found.size() - 1) << ext << found;
    }
}

// An extension is called only where it is visible (Kotlin: its own package, an
// import of its name, a star import of its package): the class's member table
// alone never proves it, whichever path types the value.
TEST(KotlinExtensionMembers, CertainOnlyWhereTheCallSeesIt) {
    const auto with = [](const std::string& imports) {
        return Files{{"shop/Store.kt", kStore + "fun make(): Store = Store()\n"},
                     {"ext/Ext.kt", "package ext\nimport shop.Store\nfun Store.shout() {}\n"},
                     {"app/App.kt", "package app\nimport shop.Store\nimport shop.make\n" + imports +
                                        "fun f(s: Store) { s.shout() }\n"
                                        "fun g() { make().shout() }\n"}};
    };
    for (const auto* from : {"app/App.kt:f", "app/App.kt:g"}) {
        for (const auto* seen : {"import ext.shout\n", "import ext.*\n"}) {
            EXPECT_NE(calls(with(seen), from).find("-calls[resolved]-> ext/Ext.kt:Store.shout\n"),
                      std::string::npos)
                << from << " " << seen << calls(with(seen), from);
        }
        for (const auto* unseen : {"", "import ext.shout as loud\n", "import ext.other\n"}) {
            const auto found = calls(with(unseen), from);
            EXPECT_EQ(found.find("-calls[resolved]-> ext/"), std::string::npos)
                << from << " " << unseen << found;
            EXPECT_NE(found.find("-calls_candidate[heuristic of 1]-> ext/Ext.kt:Store.shout\n"),
                      std::string::npos)
                << from << " " << unseen << found;
        }
    }
}

// `import ext.foo as bar` names ext.foo `bar`; an unimported `fun Store.bar()` of
// another package is no member the call sees.
// An explicit import outranks the caller's own package: `bar` of the same package
// is hidden by it too.
TEST(KotlinExtensionMembers, AnAliasDoesNotShowAnotherPackagesExtension) {
    for (const auto* other : {"other/Other.kt", "app/Other.kt"}) {
        const std::string package = std::string(other).substr(0, std::string(other).find('/'));
        const Files files{
            {"shop/Store.kt", kStore},
            {"ext/Ext.kt", "package ext\nimport shop.Store\nfun Store.foo() {}\n"},
            {other, "package " + package + "\nimport shop.Store\nfun Store.bar() {}\n"},
            {"app/App.kt", "package app\nimport shop.Store\nimport ext.foo as bar\n"
                           "fun f(s: Store) { s.bar() }\n"}};
        const auto found = calls(files, "app/App.kt:f");
        EXPECT_EQ(found.find("-calls[resolved]-> " + package + "/"), std::string::npos)
            << other << found;
    }
}

// Whether a call sees an extension is asked of the file's import indexes: the work
// one more call adds does not grow with the imports the file holds. Measured in the
// process's CPU time, not a counter the code keeps: a scan reintroduced anywhere is
// paid for whether or not it counts itself, and CPU time is not the machine's load.
// The extension is of another package, seen through its star import, among
// thousands. Linear, the 4000 imports cost the calls nothing (a ratio near 1);
// the per-call scan this replaced measured 5x.
TEST(KotlinExtensionMembers, SeeingAnExtensionDoesNotScanEveryImport) {
    const auto cpu_seconds = [](int imports, int calls) {
        std::string app = "package app\nimport shop.Store\nimport ext.*\n";
        for (int i = 0; i < imports; ++i) {
            const auto n = std::to_string(i);
            app += "import lib" + n + ".f" + n + "\nimport star" + n + ".*\n";
        }
        app += "fun f(s: Store) {\n";
        for (int i = 0; i < calls; ++i) {
            app += "  s.shout()\n";
        }
        app += "}\n";
        const Files files{{"shop/Store.kt", kStore},
                          {"ext/Ext.kt", "package ext\nimport shop.Store\nfun Store.shout() {}\n"},
                          {"app/App.kt", app}};
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        const auto start = ulsp::test::process_cpu_seconds();
        test::load(g, files);
        const double spent = ulsp::test::process_cpu_seconds() - start;
        return spent;
    };
    // The path measured runs only for a certain call: through the star import, it is one.
    const Files small{{"shop/Store.kt", kStore},
                      {"ext/Ext.kt", "package ext\nimport shop.Store\nfun Store.shout() {}\n"},
                      {"app/App.kt", "package app\nimport shop.Store\nimport ext.*\n"
                                     "fun f(s: Store) { s.shout() }\n"}};
    ASSERT_NE(calls(small, "app/App.kt:f").find("-calls[resolved]-> ext/"), std::string::npos);
    // What 2000 calls add, over the same file without them: with no imports, and with 4000.
    const auto added = [&](int imports) {
        return cpu_seconds(imports, 2000) - cpu_seconds(imports, 0);
    };
    const double few = added(0);
    const double many = added(2000);
    EXPECT_LE(many, 2 * few + 0.05)
        << "2000 calls cost " << many << " s of CPU among 4000 imports, " << few << " s among none";
}

// `fun Store.shout()` in package b is b.Store's: a.Store's value never proves it.
TEST(KotlinExtensionMembers, AnotherClassOfTheSameNameDoesNotTakeIt) {
    const Files files{{"a/Store.kt", "package a\nclass Store\n"},
                      {"b/Store.kt", "package b\nclass Store\nfun Store.shout() {}\n"},
                      {"app/App.kt", "package app\nimport a.Store\nimport b.shout\n"
                                     "fun f(s: Store) { s.shout() }\n"}};
    const auto found = calls(files, "app/App.kt:f");
    EXPECT_EQ(found.find("-calls["), std::string::npos) << found;
}

// A member the class declares or inherits wins in Kotlin when it applies; the
// arguments decide, unread: both are candidates, neither certain.
TEST(KotlinExtensionMembers, NeverOneCertainAnswerOverARealMember) {
    for (const auto* store : {"package shop\nclass Store { fun shout() {} }\n",
                              "package shop\nopen class Base { fun shout() {} }\n"
                              "class Store : Base()\n"}) {
        const Files files{{"shop/Store.kt", store},
                          {"shop/Ext.kt", "package shop\nfun Store.shout(n: Int) {}\n"},
                          {"shop/App.kt", "package shop\nfun f(s: Store) { s.shout() }\n"}};
        const auto found = calls(files, "shop/App.kt:f");
        EXPECT_EQ(found.find("-calls["), std::string::npos) << store << found;
        EXPECT_NE(found.find("-calls_candidate[heuristic of 2]-> shop/Ext.kt:Store.shout\n"),
                  std::string::npos)
            << store << found;
    }
}

TEST(KotlinExtensionMembers, AnExtensionOfABaseIsInherited) {
    const Files files{{"shop/Store.kt", "package shop\nopen class Base\nclass Store : Base()\n"},
                      {"shop/Ext.kt", "package shop\nfun Base.shout() {}\n"},
                      {"shop/App.kt", "package shop\nfun f(s: Store) { s.shout() }\n"}};
    EXPECT_EQ(calls(files, "shop/App.kt:f"), "-calls[resolved]-> shop/Ext.kt:Base.shout\n");
}

// A bare call in an extension is on `this`: the class its receiver names, by
// import or alias, never another class of that name.
TEST(KotlinExtensionMembers, ABareCallInsideIsOnTheReceiversClass) {
    const Files files{{"a/Store.kt", "package a\nclass Store { fun get() {} }\n"},
                      {"b/Store.kt", "package b\nclass Store { fun get() {} }\n"},
                      {"app/Ext.kt", "package app\nimport b.Store as Shop\n"
                                     "fun Shop.loud() { get() }\n"}};
    EXPECT_EQ(calls(files, "app/Ext.kt:Shop.loud"), "-calls[resolved]-> b/Store.kt:Store.get\n");
}

// A private top-level extension is its file's: never proven through the
// class's member table, whichever file calls it. A candidate still.
TEST(KotlinExtensionMembers, APrivateExtensionIsNoMemberOfTheClass) {
    const Files apart{{"shop/Store.kt", kStore},
                      {"shop/Ext.kt", "package shop\nprivate fun Store.shout() {}\n"},
                      {"shop/App.kt", "package shop\nfun f(s: Store) { s.shout() }\n"}};
    const Files made{{"shop/Store.kt", kStore + "fun make(): Store = Store()\n"
                                                "private fun Store.shout() {}\n"},
                     {"shop/App.kt", "package shop\nfun f() { make().shout() }\n"}};
    for (const auto& files : {apart, made}) {
        const auto found = calls(files, "shop/App.kt:f");
        EXPECT_EQ(found.find("-calls[resolved]-> shop/Ext.kt"), std::string::npos) << found;
        EXPECT_EQ(found.find("-calls[resolved]-> shop/Store.kt:Store.shout"), std::string::npos)
            << found;
        EXPECT_NE(found.find("-calls_candidate"), std::string::npos) << found;
    }
}

} // namespace
