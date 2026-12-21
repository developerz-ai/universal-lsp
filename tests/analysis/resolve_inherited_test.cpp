// A bare call inside a class reaches the members it inherits, whichever file
// declares the base, and an inheritance chain that never ends (incomplete or
// wrong source) still resolves in bounded work.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using Files = std::map<std::string, std::string>;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

struct Syntax {
    std::string language;
    std::string extension;
    /// `class NAME : BASE { BODY }`, and a method NAME running BODY.
    std::string (*type)(const std::string& name, const std::string& base, const std::string& body);
    std::string (*method)(const std::string& name, const std::string& body);

    /// Files of one directory share a package, so a base in another file is
    /// proven. A Swift file outside a SwiftPM target names no module.
    bool directory_package = true;

    std::string file(const std::string& stem) const { return stem + extension; }
};

const Syntax kJava{
    .language = "java",
    .extension = ".java",
    .type =
        [](const std::string& name, const std::string& base, const std::string& body) {
            return "class " + name + (base.empty() ? "" : " extends " + base) + " { " + body +
                   " }\n";
        },
    .method = [](const std::string& name,
                 const std::string& body) { return "void " + name + "() { " + body + " } "; }};
const Syntax kKotlin{
    .language = "kotlin",
    .extension = ".kt",
    .type =
        [](const std::string& name, const std::string& base, const std::string& body) {
            return "open class " + name + (base.empty() ? "" : " : " + base + "()") + " { " + body +
                   " }\n";
        },
    .method = [](const std::string& name,
                 const std::string& body) { return "fun " + name + "() { " + body + " }\n"; }};
const Syntax kSwift{
    .language = "swift",
    .extension = ".swift",
    .type =
        [](const std::string& name, const std::string& base, const std::string& body) {
            return "class " + name + (base.empty() ? "" : ": " + base) + " { " + body + " }\n";
        },
    .method = [](const std::string& name,
                 const std::string& body) { return "func " + name + "() { " + body + " }\n"; },
    .directory_package = false};

class InheritedCalls : public ::testing::TestWithParam<Syntax> {};

TEST_P(InheritedCalls, ReachTheBaseInThisFileOrAnother) {
    const auto& s = GetParam();
    const auto base = s.type("Base", "", s.method("audit", ""));
    const auto derived = s.type("Derived", "Base", s.method("save", "audit();"));
    {
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{s.file("Both"), base + derived}});
        EXPECT_TRUE(has_edge(g, s.file("Both") + ":Derived.save -calls[resolved]-> " +
                                    s.file("Both") + ":Base.audit"))
            << test::reference_edges(g);
    }
    if (!s.directory_package) {
        return;
    }
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{s.file("Base"), base}, {s.file("Derived"), derived}});
    EXPECT_TRUE(test::reference_edges(g).find(s.file("Derived") + ":Derived.save -calls[") !=
                std::string::npos)
        << test::reference_edges(g);
}

TEST_P(InheritedCalls, PreferTheClassesOwnMember) {
    const auto& s = GetParam();
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g, {{s.file("A"),
             s.type("Base", "", s.method("audit", "")) +
                 s.type("Derived", "Base", s.method("audit", "") + s.method("save", "audit();"))}});
    EXPECT_TRUE(has_edge(g, s.file("A") + ":Derived.save -calls[resolved]-> " + s.file("A") +
                                ":Derived.audit"))
        << test::reference_edges(g);
    EXPECT_FALSE(has_edge(g, s.file("A") + ":Derived.save -calls[resolved]-> " + s.file("A") +
                                 ":Base.audit"));
}

// No assertion on edges beyond "nothing is certain": ending at all is the test.
TEST_P(InheritedCalls, EndOnCyclicBases) {
    const auto& s = GetParam();
    const auto calls = s.method("save", "missing();");
    const std::vector<Files> projects{
        {{s.file("Self"), s.type("A", "A", calls)}},
        {{s.file("One"), s.type("A", "B", calls) + s.type("B", "A", calls)}},
        {{s.file("A"), s.type("A", "B", calls)}, {s.file("B"), s.type("B", "A", calls)}},
        {{s.file("A"), s.type("A", "B", calls)},
         {s.file("B"), s.type("B", "C", calls)},
         {s.file("C"), s.type("C", "A", calls)}},
    };
    for (const auto& files : projects) {
        SCOPED_TRACE(files.begin()->first);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        EXPECT_EQ(test::reference_edges(g).find("-calls"), std::string::npos)
            << test::reference_edges(g);
    }
}

// The member is found through the cycle's first step, and only once.
TEST_P(InheritedCalls, ResolveInsideACycle) {
    const auto& s = GetParam();
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{s.file("One"), s.type("A", "B", s.method("save", "audit();")) +
                                       s.type("B", "A", s.method("audit", ""))}});
    EXPECT_TRUE(
        has_edge(g, s.file("One") + ":A.save -calls[resolved]-> " + s.file("One") + ":B.audit"))
        << test::reference_edges(g);
}

TEST_P(InheritedCalls, ABaseNamedLikeAMemberIsStillTheBase) {
    const auto& s = GetParam();
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{s.file("A"), s.type("Store", "", s.method("audit", "")) +
                                  s.type("Derived", "Store",
                                         s.method("Store", "") + s.method("save", "audit();"))}});
    EXPECT_TRUE(
        has_edge(g, s.file("A") + ":Derived -extends[resolved]-> " + s.file("A") + ":Store"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, s.file("A") + ":Derived.save -calls[resolved]-> " + s.file("A") +
                                ":Store.audit"))
        << test::reference_edges(g);
}

// A base nothing here declares could supply the member itself: unknown.
TEST_P(InheritedCalls, AnUnknownBaseProvesNothing) {
    const auto& s = GetParam();
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{s.file("A"), s.type("Other", "", s.method("audit", "")) +
                                     s.type("Derived", "Vendor", s.method("save", "audit();"))}});
    EXPECT_EQ(test::reference_edges(g).find("-calls[resolved]"), std::string::npos)
        << test::reference_edges(g);
}

TEST_P(InheritedCalls, FollowABaseThatChanges) {
    const auto& s = GetParam();
    if (!s.directory_package) {
        return;
    }
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    const auto base = s.type("Base", "", s.method("audit", ""));
    test::load(g, {{s.file("A"), s.type("Middle", "", "")},
                   {s.file("B"), base},
                   {s.file("C"), s.type("Derived", "Middle", s.method("save", "audit();"))}});
    const auto called = [&] {
        return test::reference_edges(g).find(s.file("C") + ":Derived.save -calls[") !=
               std::string::npos;
    };
    EXPECT_FALSE(called()) << test::reference_edges(g);
    test::load(g, {{s.file("A"), s.type("Middle", "Base", "")}});
    EXPECT_TRUE(called()) << test::reference_edges(g);
    test::load(g, {{s.file("A"), s.type("Middle", "", "")}});
    EXPECT_FALSE(called()) << test::reference_edges(g);
}

INSTANTIATE_TEST_SUITE_P(Languages, InheritedCalls, ::testing::Values(kJava, kKotlin, kSwift),
                         [](const auto& param_info) { return param_info.param.language; });

// `extension Circle { ... }` is inside Circle for its members, declared in the
// same file as the type or not.
TEST(InheritedCalls, ASwiftExtensionCallsItsTypesMembers) {
    for (const auto* where : {"Circle.swift", "Extra.swift"}) {
        SCOPED_TRACE(where);
        CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        const std::string type = "struct Circle { func scale() {} }\n";
        const std::string extension = "extension Circle { func grow() { scale() } }\n";
        test::load(g, std::string(where) == "Circle.swift"
                          ? Files{{where, type + extension}}
                          : Files{{"Circle.swift", type}, {where, extension}});
        EXPECT_TRUE(has_edge(g, std::string(where) +
                                    ":Circle.grow -calls[resolved]-> Circle.swift:Circle.scale"))
            << test::reference_edges(g);
    }
}

TEST(InheritedCalls, ASwiftExtensionsComputedPropertyCallsItsTypesMembers) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"Circle.swift", "struct Circle { func area() -> Double { 1 } }\n"
                                    "extension Circle { var double: Double { area() * 2 } }\n"}});
    EXPECT_TRUE(
        has_edge(g, "Circle.swift:Circle.double -calls[resolved]-> Circle.swift:Circle.area"))
        << test::reference_edges(g);
}

} // namespace
