// C# namespaces (resolve/imports_csharp.cpp): which type a short name is.
#include "analysis/graph/code_graph.hpp"
#include "project.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g;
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

TEST(CSharpNamespaces, ATypeNothingShowsIsNotGuessed) {
    const auto found = edges({{"s.cs", kShapes}, {"u.cs", use("", "App")}});
    EXPECT_EQ(found.find("-> s.cs:"), std::string::npos) << found;
}

TEST(CSharpResolve, ARecordParameterUsesItsInheritedPropertyAcrossFiles) {
    graph::CodeGraph g;
    test::load(g, {{"base.cs", "public record Base(int Id);\n"},
                   {"item.cs", "public record Item(int Id) : Base(Id);\n"},
                   {"use.cs", "public class Use { int Id(Item i) => i.Id; }\n"}});
    const auto found = test::reference_edges(g);
    // Base supplies the positional property, so the derived record inherits it.
    EXPECT_TRUE(g.node("base.cs", "Base.Id").has_value());
    EXPECT_FALSE(g.node("item.cs", "Item.Id").has_value());
    expect(found, "use.cs:Use.Id -reads[heuristic]-> base.cs:Base.Id");
    EXPECT_EQ(found.find("-> item.cs:Item.Id\n"), std::string::npos) << found;
}

TEST(CSharpResolve, ARecordInheritsPropertyRegardlessOfBaseArgumentExpression) {
    graph::CodeGraph g;
    test::load(g, {{"base.cs", "public record Base(int Id);\n"},
                   {"item.cs", "public record Item(int Id) : Base(Id + 1);\n"},
                   {"use.cs", "public class Use { int Get(Item i) => i.Id; }\n"}});
    EXPECT_FALSE(g.node("item.cs", "Item.Id").has_value());
    expect(test::reference_edges(g), "use.cs:Use.Get -reads[heuristic]-> base.cs:Base.Id");
}

TEST(CSharpResolve, ARecordOverridesAnAbstractInheritedProperty) {
    graph::CodeGraph g;
    test::load(
        g, {{"base.cs",
             "public abstract record Base(int Other) { public abstract int Id { get; init; } }\n"},
            {"item.cs", "public record Item(int Id) : Base(Id);\n"},
            {"use.cs", "public class Use { int Get(Item i) => i.Id; }\n"}});
    EXPECT_TRUE(g.node("item.cs", "Item.Id").has_value());
    expect(test::reference_edges(g), "use.cs:Use.Get -reads[heuristic]-> item.cs:Item.Id");
}

TEST(CSharpResolve, APrivateBasePropertyDoesNotSuppressARecordProperty) {
    graph::CodeGraph g;
    test::load(g, {{"item.cs", "public record Base(int Key) { private int Id => Key; } "
                               "public record Item(int Id) : Base(Id);\n"},
                   {"use.cs", "public class Use { int Get(Item i) => i.Id; }\n"}});
    EXPECT_TRUE(g.node("item.cs", "Item.Id").has_value());
    expect(test::reference_edges(g), "use.cs:Use.Get -reads[heuristic]-> item.cs:Item.Id");
}

TEST(CSharpResolve, AQualifiedBaseSuppliesItsRecordProperty) {
    graph::CodeGraph g;
    test::load(g, {{"base.cs", "namespace Lib { public record Base(int Id); }\n"},
                   {"item.cs", "public record Item(int Id) : Lib.Base(Id);\n"},
                   {"use.cs", "public class Use { int Get(Item i) => i.Id; }\n"}});
    EXPECT_FALSE(g.node("item.cs", "Item.Id").has_value());
    expect(test::reference_edges(g), "use.cs:Use.Get -reads[heuristic]-> base.cs:Lib.Base.Id");
}

TEST(CSharpResolve, ARecordDeclaresAPropertyWhenItsBaseHasNoneAcrossFiles) {
    graph::CodeGraph g;
    test::load(g, {{"base.cs", "public record Base(int Other);\n"},
                   {"item.cs", "public record Item(int Id) : Base(Id);\n"},
                   {"use.cs", "public class Use { int Get(Item i) => i.Id; }\n"}});
    const auto found = test::reference_edges(g);
    EXPECT_FALSE(g.node("base.cs", "Base.Id").has_value());
    EXPECT_TRUE(g.node("item.cs", "Item.Id").has_value());
    expect(found, "use.cs:Use.Get -reads[heuristic]-> item.cs:Item.Id");
}

TEST(CSharpResolve, ARecordOwnsItsPropertyWhenImplementingAnInterfaceAcrossFiles) {
    graph::CodeGraph g;
    test::load(
        g, {{"interface.cs", "namespace Lib { public interface I { public int Id { get; } } }\n"},
            {"base.cs", "public record Base(int Other);\n"},
            {"item.cs", "using Lib; public record Item(int Id) : Base(Id), I;\n"},
            {"use.cs", "using Lib; public class Use { int Record(Item i) => i.Id; "
                       "int Interface(I i) => i.Id; }\n"}});
    EXPECT_TRUE(g.node("interface.cs", "Lib.I.Id").has_value());
    EXPECT_TRUE(g.node("item.cs", "Item.Id").has_value());
    const auto found = test::reference_edges(g);
    expect(found, "item.cs:Item -extends[resolved]-> interface.cs:Lib.I");
    expect(found, "use.cs:Use.Record -reads[heuristic]-> item.cs:Item.Id");
    expect(found, "use.cs:Use.Interface -reads[heuristic]-> interface.cs:Lib.I.Id");
}

TEST(CSharpResolve, ImportedBaseOwnershipIsCorrectOnFirstSettle) {
    graph::CodeGraph g;
    test::feed(g, "base.cs", "namespace Lib { public record Base(int Id); }\n");
    test::feed(g, "item.cs", "using Lib; public record Item(int Id) : Base(Id);\n");
    test::feed(g, "use.cs", "public class Use { int Get(Item i) => i.Id; }\n");
    g.settle();
    EXPECT_FALSE(g.node("item.cs", "Item.Id").has_value());
    const auto first = test::reference_edges(g);
    expect(first, "use.cs:Use.Get -reads[heuristic]-> base.cs:Lib.Base.Id");
    g.settle();
    EXPECT_EQ(first, test::reference_edges(g));
    EXPECT_FALSE(g.node("item.cs", "Item.Id").has_value());
}

TEST(CSharpResolve, ABasePropertyComingAndGoingUpdatesRecordOwnership) {
    const std::string item = "public record Item(int Id) : Base(Id);\n";
    const std::string user = "public class Use { int Get(Item i) => i.Id; }\n";
    const std::string without = "public record Base(int Other);\n";
    const std::string with = "public record Base(int Id);\n";
    graph::CodeGraph g;
    test::load(g, {{"base.cs", without}, {"item.cs", item}, {"use.cs", user}});
    EXPECT_TRUE(g.node("item.cs", "Item.Id").has_value());
    expect(test::reference_edges(g), "use.cs:Use.Get -reads[heuristic]-> item.cs:Item.Id");
    test::feed(g, "base.cs", with);
    g.settle();
    EXPECT_FALSE(g.node("item.cs", "Item.Id").has_value());
    EXPECT_EQ(test::reference_edges(g),
              edges({{"base.cs", with}, {"item.cs", item}, {"use.cs", user}}));
    test::feed(g, "base.cs", without);
    g.settle();
    EXPECT_TRUE(g.node("item.cs", "Item.Id").has_value());
    EXPECT_EQ(test::reference_edges(g),
              edges({{"base.cs", without}, {"item.cs", item}, {"use.cs", user}}));
    g.remove("base.cs");
    g.settle();
    EXPECT_TRUE(g.node("item.cs", "Item.Id").has_value());
    EXPECT_EQ(test::reference_edges(g), edges({{"item.cs", item}, {"use.cs", user}}));
}

TEST(CSharpNamespaces, ANamespaceComingAndGoingLeavesNothingStale) {
    const auto user = use("using Acme.Shapes;\n", "App");
    graph::CodeGraph g;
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

} // namespace
