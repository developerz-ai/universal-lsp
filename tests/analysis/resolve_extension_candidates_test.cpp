// Dart `extension StoreX on Store { void shout() {} }`, Scala 3 `extension (s:
// Store) def shout()` and a Scala 2 implicit class add methods a value of another
// class is called with. Neither plugin types a receiver, so `s.shout()` never has
// a certain target: each extension of the name is a candidate, beside any member
// of that name, whatever the receiver's class, its bases or a class of the same
// name elsewhere. Never dropped, never certain.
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

/// `found` holds `target` as one of `of` candidates, and no certain edge.
void candidate(const std::string& found, const std::string& target, int of) {
    EXPECT_EQ(found.find("-calls["), std::string::npos) << found;
    EXPECT_NE(
        found.find("-calls_candidate[heuristic of " + std::to_string(of) + "]-> " + target + "\n"),
        std::string::npos)
        << found;
}

TEST(DartExtensions, TheExtensionOwnsItsMembers) {
    const auto f = test::extract("dart", "extension StoreX on Store { void shout() {} }\n"
                                         "extension on Store { void hush() {} }\n");
    const auto x = test::find_def(f, "StoreX");
    ASSERT_NE(x, extract::kNone);
    const auto shout = test::find_def(f, "StoreX.shout");
    ASSERT_NE(shout, extract::kNone);
    EXPECT_EQ(f.defs.parent[shout], x);
    EXPECT_NE(test::find_def(f, "hush"), extract::kNone) << "an unnamed one owns nothing";
}

const std::string kDartApp = "import 'store.dart';\nimport 'ext.dart';\n"
                             "void f(Store s) { s.shout(); }\n";

TEST(DartExtensions, ACallOnAValueIsACandidateAcrossFiles) {
    for (const auto* ext : {"import 'store.dart';\nextension StoreX on Store { void shout() {} }\n",
                            // on a base, generic, on another Store: the value may still take it
                            "import 'store.dart';\nextension StoreX on Base { void shout() {} }\n",
                            "extension StoreX<T> on Box<T> { void shout() {} }\n",
                            "class Store {}\nextension StoreX on Store { void shout() {} }\n"}) {
        const Files files{{"lib/store.dart", "class Base {}\nclass Store extends Base {}\n"},
                          {"lib/ext.dart", ext},
                          {"lib/app.dart", kDartApp}};
        SCOPED_TRACE(ext);
        candidate(calls(files, "lib/app.dart"), "lib/ext.dart:StoreX.shout", 1);
    }
}

TEST(DartExtensions, ARealMemberStaysACandidateBesideIt) {
    const Files files{{"lib/store.dart", "class Store { void shout() {} }\n"},
                      {"lib/ext.dart", "import 'store.dart';\n"
                                       "extension StoreX on Store { void shout() {} }\n"},
                      {"lib/app.dart", kDartApp}};
    const auto found = calls(files, "lib/app.dart");
    candidate(found, "lib/ext.dart:StoreX.shout", 2);
    candidate(found, "lib/store.dart:Store.shout", 2);
}

TEST(ScalaExtensions, AScala3ExtensionIsAFunction) {
    const auto f =
        test::extract("scala", "package shop\nextension (s: Store) def shout(): Unit = ()\n"
                               "object O { extension (s: Store) def hush(): Unit = () }\n");
    for (const auto* q : {"shout", "O.hush"}) {
        const auto d = test::find_def(f, q);
        ASSERT_NE(d, extract::kNone) << q;
        EXPECT_EQ(f.defs.kind[d], extract::DefKind::function) << q;
    }
}

const std::string kScalaApp = "package app\nimport shop._\n"
                              "object App { def f(s: Store): Unit = { s.shout() } }\n";

TEST(ScalaExtensions, ACallOnAValueIsACandidateAcrossFiles) {
    for (const auto* ext :
         {"package shop\nextension (s: Store) def shout(): Unit = ()\n",
          "package shop\nextension (b: Base) def shout(): Unit = ()\n",
          "package shop\nextension [T](b: Box[T]) def shout(): Unit = ()\n",
          "package other\nclass Store\nextension (s: Store) def shout(): Unit = ()\n"}) {
        const Files files{
            {"shop/Store.scala", "package shop\nclass Base\nclass Store extends Base\n"},
            {"shop/Ext.scala", ext},
            {"app/App.scala", kScalaApp}};
        SCOPED_TRACE(ext);
        candidate(calls(files, "app/App.scala:App.f"), "shop/Ext.scala:shout", 1);
    }
}

TEST(ScalaExtensions, AnImplicitClassAndARealMemberAreCandidates) {
    const Files files{
        {"shop/Store.scala", "package shop\nclass Store { def shout(): Unit = () }\n"},
        {"shop/Ext.scala", "package shop\nobject Syntax {\n"
                           "  implicit class Loud(s: Store) { def shout(): Unit = () }\n"
                           "}\n"},
        {"app/App.scala", kScalaApp}};
    const auto found = calls(files, "app/App.scala:App.f");
    candidate(found, "shop/Ext.scala:Syntax.Loud.shout", 2);
    candidate(found, "shop/Store.scala:Store.shout", 2);
}

} // namespace
