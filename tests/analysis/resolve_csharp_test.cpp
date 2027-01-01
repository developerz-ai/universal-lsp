// C# namespaces (resolve/imports_csharp.cpp): which type a short name is.
#include "one_save.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

const std::string kShapes = "namespace Acme.Shapes { public class Circle { } }\n";
const std::string kDrafts = "namespace Acme.Drafts { public class Circle { } }\n";

std::string use(const std::string& head, const std::string& space) {
    return head + "namespace " + space + " { class User { void Go() { new Circle(); } } }\n";
}

TEST(CSharpNamespaces, AUsingBringsItsTypes) {
    const auto found =
        edges({{"s.cs", kShapes}, {"d.cs", kDrafts}, {"u.cs", use("using Acme.Shapes;\n", "App")}});
    expect(found, "u.cs:App.User.Go -instantiates[resolved]-> s.cs:Acme.Shapes.Circle");
    expect(found, "u.cs -imports[resolved]-> s.cs");
    EXPECT_EQ(found.find("d.cs"), std::string::npos) << found;
}

TEST(CSharpNamespaces, AnEnclosingNamespacesTypesNeedNoUsing) {
    expect(edges({{"s.cs", kShapes}, {"d.cs", kDrafts}, {"u.cs", use("", "Acme.Shapes.Inner")}}),
           "u.cs:Acme.Shapes.Inner.User.Go -instantiates[resolved]-> s.cs:Acme.Shapes.Circle");
}

TEST(CSharpNamespaces, TheEnclosingNamespaceHidesAUsing) {
    const auto found = edges({{"s.cs", kShapes},
                              {"d.cs", kDrafts},
                              {"u.cs", use("using Acme.Shapes;\n", "Acme.Drafts")}});
    expect(found, "u.cs:Acme.Drafts.User.Go -instantiates[resolved]-> d.cs:Acme.Drafts.Circle");
    EXPECT_EQ(found.find("-> s.cs:"), std::string::npos) << found;
}

TEST(CSharpNamespaces, AFileTypeIsSeenByItsFileAlone) {
    const std::string own =
        "namespace App {\n"
        "  file class Row { public void Go() { } }\n"
        "  file static class Ext { public static void Shout(this User u) { } }\n"
        "  class User { void Run() { new Row().Go(); this.Shout(); } }\n"
        "}\n";
    const auto found =
        edges({{"a.cs", own},
               {"b.cs",
                "namespace App { class Other { void Run(User u) { new Row(); u.Shout(); } } }\n"}});
    expect(found, "a.cs:App.User.Run -instantiates[resolved]-> a.cs:App.Row");
    expect(found, "a.cs:App.User.Run -calls[resolved]-> a.cs:App.Ext.Shout");
    EXPECT_EQ(found.find("b.cs:App.Other.Run -instantiates"), std::string::npos) << found;
    EXPECT_EQ(found.find("b.cs:App.Other.Run -calls"), std::string::npos) << found;
}

TEST(CSharpNamespaces, TwoUsingsWithTheNameAreCandidates) {
    const auto found = edges({{"s.cs", kShapes},
                              {"d.cs", kDrafts},
                              {"u.cs", use("using Acme.Shapes;\nusing Acme.Drafts;\n", "App")}});
    expect(found, "u.cs:App.User.Go -instantiates_candidate[heuristic of 2]-> "
                  "s.cs:Acme.Shapes.Circle");
    expect(found, "u.cs:App.User.Go -instantiates_candidate[heuristic of 2]-> "
                  "d.cs:Acme.Drafts.Circle");
}

TEST(CSharpNamespaces, AUsingIsReadFromTheNamespaceItIsWrittenIn) {
    // `using Shapes;` inside Acme is Acme.Shapes.
    const std::string root = "namespace Shapes { public class Circle { } }\n";
    const auto inner = [](const std::string& head) {
        return "namespace Acme { " + head + " class User { void Go() { new Circle(); } } }\n";
    };
    expect(edges({{"s.cs", kShapes}, {"r.cs", root}, {"u.cs", inner("using Shapes;")}}),
           "u.cs:Acme.User.Go -instantiates[resolved]-> s.cs:Acme.Shapes.Circle");
}

TEST(CSharpNamespaces, AGlobalUsingPathIsReadFromTheRoot) {
    // Inside Acme, `Shapes` is Acme.Shapes and `global::Shapes` is not.
    const std::string root = "namespace Shapes { public class Circle { } }\n";
    const auto user = [](const std::string& head, const std::string& type) {
        return "namespace Acme { " + head + " class User { void Go() { new " + type + "(); } } }\n";
    };
    const auto space = edges(
        {{"s.cs", kShapes}, {"r.cs", root}, {"u.cs", user("using global::Shapes;", "Circle")}});
    expect(space, "u.cs -imports[resolved]-> r.cs");
    expect(space, "u.cs:Acme.User.Go -instantiates[resolved]-> r.cs:Shapes.Circle");
    EXPECT_EQ(space.find("-> s.cs"), std::string::npos) << space;

    // An alias of a type at the root: `global::` and one name.
    const auto alias = edges({{"r.cs", "public class Circle { }\n"},
                              {"s.cs", kShapes},
                              {"u.cs", user("using Round = global::Circle;", "Round")}});
    expect(alias, "u.cs:Acme.User.Go -instantiates[resolved]-> r.cs:Circle");
    EXPECT_EQ(alias.find("-> s.cs"), std::string::npos) << alias;
}

TEST(CSharpNamespaces, ANewObjectsMethodIsItsTypes) {
    const std::string lib = "namespace Shop { public class Store { public void Find() {} "
                            "public static void Open() {} } }\n";
    const std::string user = "using Shop;\nnamespace App { class User { void Go() { "
                             "new Store().Find(); Store.Open(); } } }\n";
    const auto found = edges({{"s.cs", lib}, {"u.cs", user}});
    expect(found, "u.cs:App.User.Go -calls[resolved]-> s.cs:Shop.Store.Find");
    expect(found, "u.cs:App.User.Go -calls[resolved]-> s.cs:Shop.Store.Open");
}

// `using A = C;` in the namespace around the use is nearer than the namespace `A` at the root.
TEST(CSharpNamespaces, APathThatStartsWithAnAliasIsNotProvenByTheNamespaceOfThatName) {
    const std::string desk = "{ public class Desk {\n  public void Open() {}\n"
                             "  public static void Shut() {}\n} }\n";
    const auto of = [&](const std::string& alias) {
        return edges({{"a.cs", "namespace A " + desk + "namespace C " + desk},
                      {"u.cs", "namespace App {\n" + alias +
                                   "  class User {\n    void Given(A.Desk d) { d.Open(); }\n"
                                   "    void Made() { new A.Desk().Open(); }\n"
                                   "    void Named() { A.Desk.Shut(); }\n  }\n}\n"}});
    };
    const auto plain = of("");
    const auto aliased = of("  using A = C;\n");
    const auto elsewhere = of("}\nnamespace Far {\n  using A = C;\n}\nnamespace App {\n");
    for (const std::string use :
         {"Given -calls[resolved]-> a.cs:A.Desk.Open", "Made -calls[resolved]-> a.cs:A.Desk.Open",
          "Named -calls[resolved]-> a.cs:A.Desk.Shut"}) {
        expect(plain, "u.cs:App.User." + use);
        EXPECT_EQ(aliased.find("u.cs:App.User." + use), std::string::npos) << aliased;
    }
    expect(aliased, "u.cs:App.User.Made -calls[resolved]-> a.cs:C.Desk.Open");
    expect(aliased, "u.cs:App.User.Named -calls[resolved]-> a.cs:C.Desk.Shut");
    // Of an object the type is asked for in each place that writes `A`, the alias's too
    // (types/places.hpp), and is a guess where they differ.
    expect(elsewhere, "u.cs:App.User.Named -calls[resolved]-> a.cs:A.Desk.Shut");
    expect(elsewhere, "u.cs:App.User.Given -calls_candidate[heuristic of 1]-> a.cs:A.Desk.Open");
}

// The path stands in b.cs, and so does the alias that comes: u.cs, which asks through it, says
// no word of either.
TEST(CSharpNamespaces, AnAliasThatComesReachesWhoAskedThroughItsFile) {
    const auto held = [](const std::string& alias) {
        return "namespace App {\n" + alias +
               "  public class Maker { public A.Inner.Desk Make() { return null; } }\n"
               "  public class Till : A.Inner.Desk { }\n}\n";
    };
    const std::string desk = ".Inner { public class Desk { public void Open() {} } }\n";
    for (const std::string use :
         {"void Go(Maker maker) { maker.Make().Open(); }", "void Go(Till till) { till.Open(); }"}) {
        const test::Save save{"an alias comes",
                              {{"a.cs", "namespace A" + desk + "namespace C" + desk},
                               {"b.cs", held("")},
                               {"u.cs", "namespace App { class User { " + use + " } }\n"}},
                              {{"b.cs", held("  using A = C;\n")}}};
        test::leaves_what_a_fresh_graph_says(save, test::Start::extracted);
        test::leaves_what_a_fresh_graph_says(save, test::Start::restored);
    }
}

TEST(CSharpNamespaces, ATypeNothingShowsIsNotGuessed) {
    const auto found = edges({{"s.cs", kShapes}, {"u.cs", use("", "App")}});
    EXPECT_EQ(found.find("-> s.cs:"), std::string::npos) << found;
}

TEST(CSharpNamespaces, ANamespaceComingAndGoingLeavesNothingStale) {
    const auto user = use("using Acme.Shapes;\n", "App");
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"u.cs", user}});
    EXPECT_EQ(test::reference_edges(g), "");
    test::feed(g, "s.cs", kShapes);
    g.settle();
    EXPECT_EQ(test::reference_edges(g), edges({{"u.cs", user}, {"s.cs", kShapes}}));
    test::feed(g, "s.cs", kDrafts);
    g.settle();
    EXPECT_EQ(test::reference_edges(g), edges({{"u.cs", user}, {"s.cs", kDrafts}}));
    g.remove("s.cs");
    g.settle();
    EXPECT_EQ(test::reference_edges(g), "");
}

TEST(CSharpNamespaces, ARecoveredBlockUsingNamesOnlyItsNamespace) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"use.cs", "{\nusing Acme.Shapes;\n}\n"},
                   {"type.cs", "namespace Acme { public class Shapes { } }\n"}});
    EXPECT_EQ(test::reference_edges(g), "");

    test::feed(g, "other.cs", "namespace Other.Shapes;\n");
    g.settle();
    EXPECT_EQ(test::reference_edges(g), "");

    test::feed(g, "shapes.cs", "namespace Acme.Shapes;\n");
    g.settle();
    const auto found = test::reference_edges(g);
    expect(found, "use.cs -references[resolved]-> shapes.cs:Acme.Shapes");
    EXPECT_EQ(found.find("-> type.cs:"), std::string::npos) << found;
    EXPECT_EQ(found.find("-> other.cs:"), std::string::npos) << found;

    g.remove("shapes.cs");
    g.settle();
    EXPECT_EQ(test::reference_edges(g), "");
}

TEST(CSharpNamespaces, AUsingLocalDeclarationStillNamesATypeByArity) {
    const std::string user = "class User {\n"
                             "  void Plain() { using Acme.Shapes item = null; }\n"
                             "  void Generic() { using Acme.Shapes<int> item = null; }\n"
                             "}\n";
    const std::string plain = "namespace Acme { public class Shapes : System.IDisposable { "
                              "public void Dispose() { } } }\n";
    const std::string generic = "namespace Acme { public class Shapes<T> : System.IDisposable { "
                                "public void Dispose() { } } }\n";
    const auto found = edges({{"use.cs", user},
                              {"shapes.cs", "namespace Acme.Shapes;\n"},
                              {"plain.cs", plain},
                              {"generic.cs", generic}});
    expect(found, "use.cs:User.Plain -references[resolved]-> plain.cs:Acme.Shapes");
    expect(found, "use.cs:User.Generic -references[resolved]-> generic.cs:Acme.Shapes");
    EXPECT_EQ(found.find("-> shapes.cs:"), std::string::npos) << found;
}

} // namespace
