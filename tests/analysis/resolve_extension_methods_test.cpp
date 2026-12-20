// A C# extension method (`static void Shout(this Store s)`) is called on a value:
// `s.Shout()` on a typed Store reaches it. Certain only when it is the one
// extension of that name the value's class (or a base) takes and its namespace
// is in scope where it is called (a using, a global using, the namespace around);
// otherwise each one the value may take is a candidate. A class of the same name
// in another namespace never takes it, and a member of the same name is never
// hidden by one in scope: both are candidates then, the arguments decide.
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

const std::string kStore = "namespace Shop { public class Store { public void Get() {} } }\n";
const std::string kExt = "using Shop;\nnamespace Ext {\n"
                         "  public static class X { public static void Shout(this Store s) {} }\n"
                         "}\n";
const char* const kShout = "-calls[resolved]-> Ext/X.cs:Ext.X.Shout\n";

/// App/App.cs: `F(Store s)` calls `s.Shout()`, with `head` before its namespace.
Files app(const std::string& head, const std::string& ext = kExt) {
    return {
        {"Shop/Store.cs", kStore},
        {"Ext/X.cs", ext},
        {"App/App.cs", head + "namespace App { class A { void F(Store s) { s.Shout(); } } }\n"}};
}

TEST(CSharpExtensionMethods, OneDefinitionMarkedWithItsReceiver) {
    const auto f = test::extract("csharp", kExt);
    const auto d = test::find_def(f, "Ext.X.Shout");
    ASSERT_NE(d, extract::kNone);
    EXPECT_EQ(f.defs.kind[d], extract::DefKind::method);
    EXPECT_NE(f.defs.modifiers[d] & extract::modifier::receiver, 0U);
    EXPECT_EQ(f.receiver_of(d), "Store");
    const auto generic = test::extract(
        "csharp",
        "static class Y { static void A<T>(this T t) {} static void B(this Shop.Store s) {}"
        " static void C(Store s) {} }\n");
    for (const auto* q : {"Y.A", "Y.B"}) {
        const auto g = test::find_def(generic, q);
        ASSERT_NE(g, extract::kNone) << q;
        EXPECT_NE(generic.defs.modifiers[g] & extract::modifier::receiver, 0U) << q;
        EXPECT_EQ(generic.receiver_of(g), "") << q << ": no one name spells its receiver";
    }
    EXPECT_EQ(generic.defs.modifiers[test::find_def(generic, "Y.C")] & extract::modifier::receiver,
              0U);
}

TEST(CSharpExtensionMethods, CertainWhereAUsingNamesItsNamespace) {
    EXPECT_EQ(calls(app("using Shop;\nusing Ext;\n"), "App/App.cs:App.A.F"), kShout);
    // A using inside the namespace, and a file-scoped namespace.
    const Files inside{{"Shop/Store.cs", kStore},
                       {"Ext/X.cs", kExt},
                       {"App/App.cs", "namespace App { using Shop; using Ext;\n"
                                      "  class A { void F(Store s) { s.Shout(); } } }\n"}};
    EXPECT_EQ(calls(inside, "App/App.cs:App.A.F"), kShout);
    const Files scoped{{"Shop/Store.cs", kStore},
                       {"Ext/X.cs", kExt},
                       {"App/App.cs",
                        "using Shop;\nusing Ext;\nnamespace App;\n"
                        "class A { void F() { var s = new Store(); s.Shout(); } }\n"}};
    EXPECT_EQ(calls(scoped, "App/App.cs:App.A.F"), kShout);
}

TEST(CSharpExtensionMethods, CertainInItsOwnNamespaceAndWhereAGlobalUsingNamesIt) {
    const Files within{{"Shop/Store.cs", kStore},
                       {"Ext/X.cs", kExt},
                       {"Ext/App.cs", "using Shop;\nnamespace Ext.Inner {\n"
                                      "  class A { void F(Store s) { s.Shout(); } } }\n"}};
    EXPECT_EQ(calls(within, "Ext/App.cs:Ext.Inner.A.F"), kShout);
    auto global = app("using Shop;\n");
    global.emplace("GlobalUsings.cs", "global using Ext;\n");
    EXPECT_EQ(calls(global, "App/App.cs:App.A.F"), kShout);
}

// Not shown to the call by anything read here: what it may mean, not what it does.
TEST(CSharpExtensionMethods, ACandidateWhenItsNamespaceIsNotProvenInScope) {
    EXPECT_EQ(calls(app("using Shop;\n"), "App/App.cs:App.A.F"),
              "-calls_candidate[heuristic of 1]-> Ext/X.cs:Ext.X.Shout\n");
}

TEST(CSharpExtensionMethods, CandidatesWhenSeveralMayBeMeant) {
    auto files = app("using Shop;\nusing Ext;\nusing More;\n");
    files.emplace("More/Y.cs",
                  "using Shop;\nnamespace More {\n"
                  "  public static class Y { public static void Shout(this Store s) {} }\n"
                  "}\n");
    EXPECT_EQ(calls(files, "App/App.cs:App.A.F"),
              "-calls_candidate[heuristic of 2]-> Ext/X.cs:Ext.X.Shout\n"
              "-calls_candidate[heuristic of 2]-> More/Y.cs:More.Y.Shout\n");
}

TEST(CSharpExtensionMethods, AnExtensionOfABaseOrAnInterfaceIsTheDerivedClasss) {
    for (const auto* base : {"Base", "IBase"}) {
        const std::string kind = base[0] == 'I' ? "interface" : "class";
        const Files files{
            {"Shop/Store.cs", "namespace Shop { public " + kind + " " + base +
                                  " {}\n  public class Store : " + base + " {} }\n"},
            {"Ext/X.cs",
             "using Shop;\nnamespace Ext {\n  public static class X { public static void"
             " Shout(this " +
                 std::string(base) + " b) {} }\n}\n"},
            {"App/App.cs", "using Shop;\nusing Ext;\n"
                           "namespace App { class A { void F(Store s) { s.Shout(); } } }\n"}};
        EXPECT_EQ(calls(files, "App/App.cs:App.A.F"), kShout) << base;
    }
}

TEST(CSharpExtensionMethods, AGenericReceiverStaysACandidate) {
    const auto ext = "namespace Ext {\n  public static class X { public static void Shout<T>(this T"
                     " s) {} }\n}\n";
    EXPECT_EQ(calls(app("using Shop;\nusing Ext;\n", ext), "App/App.cs:App.A.F"),
              "-calls_candidate[heuristic of 1]-> Ext/X.cs:Ext.X.Shout\n");
}

// Ext's `Store` is Other.Store: Shop.Store's value never takes it.
TEST(CSharpExtensionMethods, AClassOfTheSameNameInAnotherNamespaceDoesNotTakeIt) {
    auto files = app("using Shop;\nusing Ext;\n",
                     "using Other;\nnamespace Ext {\n  public static class X { public static void"
                     " Shout(this Store s) {} }\n}\n");
    files.emplace("Other/Store.cs", "namespace Other { public class Store {} }\n");
    EXPECT_EQ(calls(files, "App/App.cs:App.A.F"), "");
}

// C# calls the member when it applies, the extension when it does not (an
// overload: `Shout(int)` beside `Shout()`). The arguments decide, unread here:
// with an extension in scope both are candidates; without one, the member.
TEST(CSharpExtensionMethods, ARealMemberIsNeverHidden) {
    for (const auto* store :
         {"namespace Shop { public class Store { public void Shout(int n) {} } }\n",
          "namespace Shop { public class Base { public void Shout(int n) {} }\n"
          "  public class Store : Base {} }\n"}) {
        auto in_scope = app("using Shop;\nusing Ext;\n");
        in_scope["Shop/Store.cs"] = store;
        const auto found = calls(in_scope, "App/App.cs:App.A.F");
        EXPECT_EQ(found.find("-calls["), std::string::npos) << store << found;
        EXPECT_NE(found.find("-calls_candidate[heuristic of 2]-> Ext/X.cs:Ext.X.Shout\n"),
                  std::string::npos)
            << store << found;
        auto out_of_scope = app("using Shop;\n");
        out_of_scope["Shop/Store.cs"] = store;
        const auto member = calls(out_of_scope, "App/App.cs:App.A.F");
        EXPECT_EQ(member.find("Ext/X.cs"), std::string::npos) << store << member;
        EXPECT_NE(member.find("-calls[resolved]-> Shop/Store.cs:Shop."), std::string::npos)
            << store << member;
    }
}

TEST(CSharpExtensionMethods, AStaticCallStaysOnTheClass) {
    const Files files{{"Shop/Store.cs", kStore},
                      {"Ext/X.cs", kExt},
                      {"App/App.cs",
                       "using Shop;\nusing Ext;\n"
                       "namespace App { class A { void F(Store s) { X.Shout(s); } } }\n"}};
    EXPECT_EQ(calls(files, "App/App.cs:App.A.F"), kShout);
}

// A value whose type is not told may take any extension of the name: a candidate.
TEST(CSharpExtensionMethods, AnUntypedValueMayTakeIt) {
    const Files files{{"Shop/Store.cs", kStore},
                      {"Ext/X.cs", kExt},
                      {"App/App.cs", "using Shop;\nusing Ext;\n"
                                     "namespace App { class A { void F() { var s = Make(); "
                                     "s.Shout(); } } }\n"}};
    EXPECT_NE(calls(files, "App/App.cs:App.A.F")
                  .find("-calls_candidate[heuristic of 1]-> Ext/X.cs:Ext.X.Shout\n"),
              std::string::npos)
        << calls(files, "App/App.cs:App.A.F");
}

// Another file's save changes what is in scope or what an extension is written on:
// the call resolves again, as a fresh index would.
TEST(CSharpExtensionMethods, ASaveElsewhereResolvesTheCallAgain) {
    auto files = app("using Shop;\n");
    files.emplace("Other/Store.cs", "namespace Other { public class Store {} }\n");
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto save = [&](const std::string& path, const std::string& text) {
        files[path] = text;
        test::feed(g, path, text);
        g.settle();
        CodeGraph fresh{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(fresh, files);
        EXPECT_EQ(g.dump_edges(), fresh.dump_edges()) << path << ":\n" << text;
    };
    save("GlobalUsings.cs", "global using Ext;\n");
    save("GlobalUsings.cs", "using Ext;\n");
    save("GlobalUsings.cs", "global using Ext;\n");
    save("Ext/X.cs", "using Other;\n" + kExt.substr(kExt.find('\n') + 1));
    save("Ext/X.cs", kExt);
    save("Ext/X.cs", "using Shop;\nnamespace Ext {\n"
                     "  public static class X { public static void Shout(Store s) {} }\n}\n");
    save("Ext/X.cs", kExt);
    EXPECT_EQ(calls(files, "App/App.cs:App.A.F"), kShout);
}

} // namespace
