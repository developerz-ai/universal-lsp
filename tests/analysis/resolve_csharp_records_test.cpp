// C# record parameters (extract/csharp_records.cpp, Lookup::find_member): a
// positional parameter is the record's property unless an accessible member of
// a base class supplies it. Which base a name binds to is proved by the
// resolver, never by finding a record of that spelling in the same file.
#include "project.hpp"
#include "support.hpp"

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

void expect_no(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

const std::string kGet = "{ int Get() { return this.Id; } }";

// Which `Base` a record's base names, and whether it has the member, is the
// resolver's to prove (namespaces, aliases, other files): extraction marks every
// parameter of a record with a base class, whatever this file shows.
TEST(CSharpRecords, ARecordWithABaseClassLeavesItsParametersToTheResolver) {
    // "own", "handed" (the resolver asks the base) or "none".
    const auto property = [](const std::string& source) -> std::string {
        const auto facts = test::extract("csharp", source);
        const auto id = test::find_def(facts, "Item.Id");
        if (id == extract::kNone) {
            return "none";
        }
        return (facts.defs.modifiers[id] & extract::modifier::handed) != 0 ? "handed" : "own";
    };
    for (const std::string base :
         {"", "record Base(int Key);", "record Base(int Id);",
          "record Base(int Key) { public int Id { get; } }", "record Base(int Key) : Root(Key);",
          "namespace A { record Base(int Key); }\nnamespace B { record Base(int Key); }"}) {
        EXPECT_EQ(property(base + "\nrecord Item(int Id) : Base(Id);\n"), "handed") << base;
        EXPECT_EQ(property(base + "\nrecord Item(int Id) : Base(Id + 1);\n"), "handed") << base;
        EXPECT_EQ(property(base + "\nrecord Item(int Id) : Base(0);\n"), "handed") << base;
    }
    // No base class: an interface takes no arguments.
    EXPECT_EQ(property("record Item(int Id);\n"), "own");
    EXPECT_EQ(property("interface IHasId { int Id { get; } }\nrecord Item(int Id) : IHasId;\n"),
              "own");
    // The body declares it: that property is the one definition.
    const auto body = test::extract(
        "csharp", "record Item(int Id) : Base(Id) { public int Id { get; } = Id; }\n");
    int ids = 0;
    for (const auto q : body.defs.qualified_name) {
        ids += body.str(q) == "Item.Id";
    }
    EXPECT_EQ(ids, 1);
    EXPECT_EQ(property("record Item(int Id) : Base(Id) { public int Id { get; } = Id; }\n"), "own");
}

// A base argument need not be the bare parameter: `Base(Id + 1)` still
// inherits `Base.Id`, and no `Derived.Id` is synthesized.
TEST(CSharpRecords, AnInheritedMemberWinsWhateverTheBaseIsHanded) {
    for (const std::string arguments : {"Id + 1", "0", "Id"}) {
        const auto found = edges({{"a.cs", "record Base(int Id);\nrecord Derived(int Id) : Base(" +
                                               arguments + ") " + kGet + "\n"}});
        expect(found, "a.cs:Derived.Get -reads[resolved]-> a.cs:Base.Id");
        expect_no(found, "-> a.cs:Derived.Id");
    }
}

// The `Base` of `namespace N` is N's, not the global one of that spelling.
TEST(CSharpRecords, TheBaseIsTheNamespacesNotTheSameSpelling) {
    const auto found = edges({{"a.cs", "record Base(int Id);\n"
                                       "namespace N { record Base(int Value); }\n"
                                       "namespace N { record D(int Id) : Base(Id) " +
                                           kGet + " }\n"}});
    expect(found, "a.cs:N.D.Get -reads[resolved]-> a.cs:N.D.Id");
    expect_no(found, "-> a.cs:Base.Id");
    const auto facts = test::extract("csharp", "record Base(int Id);\n"
                                               "namespace N { record Base(int Value); }\n"
                                               "namespace N { record D(int Id) : Base(Id); }\n");
    EXPECT_NE(test::find_def(facts, "N.D.Id"), extract::kNone);
}

// `using Base = Lib.RealBase;` binds `Base` to Lib's, whatever the root declares.
TEST(CSharpRecords, AnAliasedBaseIsNotTheRecordOfThatSpelling) {
    const auto found =
        edges({{"lib.cs", "namespace Lib { public record RealBase(int Key); }\n"},
               {"a.cs", "record Base(int Id);\nnamespace App {\n  using Base = Lib.RealBase;\n"
                        "  record Item(int Id) : Base(Id) " +
                            kGet + "\n}\n"}});
    expect(found, "a.cs:App.Item.Get -reads[resolved]-> a.cs:App.Item.Id");
    expect_no(found, "-> a.cs:Base.Id");
    // With the property on Lib's record, it is that one.
    const auto real =
        edges({{"lib.cs", "namespace Lib { public record RealBase(int Id); }\n"},
               {"a.cs", "record Base(int Id);\nnamespace App {\n  using Base = Lib.RealBase;\n"
                        "  record Item(int Id) : Base(Id) " +
                            kGet + "\n}\n"}});
    expect(real, "a.cs:App.Item.Get -reads[resolved]-> lib.cs:Lib.RealBase.Id");
    expect_no(real, "-> a.cs:Base.Id");
    expect_no(real, "-> a.cs:App.Item.Id");
    const auto facts = test::extract("csharp", "record Base(int Id);\nnamespace App {\n"
                                               "  using Base = Lib.RealBase;\n"
                                               "  record Item(int Id) : Base(Id);\n}\n");
    const auto id = test::find_def(facts, "App.Item.Id");
    ASSERT_NE(id, extract::kNone);
    EXPECT_NE(facts.defs.modifiers[id] & extract::modifier::handed, 0U);
}

// A qualified base (`Lib.Base(0)`) is bound as C# binds it: its namespace's.
TEST(CSharpRecords, AQualifiedBaseIsAskedLikeABareOne) {
    const std::string lib = "namespace Lib { public record Base(int Key); }\n"
                            "namespace Other { public record Base(int Id); }\n";
    const auto own =
        edges({{"lib.cs", lib}, {"a.cs", "record D(int Id) : Lib.Base(0) " + kGet + "\n"}});
    expect(own, "a.cs:D.Get -reads[resolved]-> a.cs:D.Id");
    expect_no(own, "-> lib.cs:Other.Base.Id");
    const auto inherited =
        edges({{"lib.cs", lib}, {"a.cs", "record D(int Id) : Other.Base(Id) " + kGet + "\n"}});
    expect(inherited, "a.cs:D.Get -reads[resolved]-> lib.cs:Other.Base.Id");
    expect_no(inherited, "-> a.cs:D.Id");
}

// A base's private or static member supplies no positional property.
TEST(CSharpRecords, OnlyAnAccessibleInstanceMemberOfTheBaseDisplacesTheParameter) {
    const std::string item = "record Item(int Id) : Base(Id) " + kGet + "\n";
    for (const std::string base : {"record Base(int Key) { private int Id { get; init; } }\n",
                                   "record Base(int Key) { int Id; }\n",
                                   "record Base(int Key) { public static int Id; }\n"}) {
        const auto found = edges({{"b.cs", base}, {"a.cs", item}});
        expect(found, "a.cs:Item.Get -reads[resolved]-> a.cs:Item.Id");
        expect_no(found, "-> b.cs:Base.Id");
    }
    for (const std::string base : {"record Base(int Key) { protected int Id { get; init; } }\n",
                                   "record Base(int Key) { public int Id { get; init; } }\n"}) {
        expect(edges({{"b.cs", base}, {"a.cs", item}}),
               "a.cs:Item.Get -reads[resolved]-> b.cs:Base.Id");
    }
}

// An interface takes no constructor arguments: `: IHasId` gives no base class,
// and the record's own property implements the interface's.
TEST(CSharpRecords, AnInterfaceIsNoBaseClass) {
    const auto found = edges({{"a.cs", "interface IHasId { int Id { get; } }\n"
                                       "record Item(int Id) : IHasId " +
                                           kGet + "\n"}});
    expect(found, "a.cs:Item.Get -reads[resolved]-> a.cs:Item.Id");
}

} // namespace
