// `typedef NS_ENUM(NSInteger, State) { ... };` is an enum to the parser, in the three
// languages whose files hold one, and every byte of it keeps its offset.
#include "analysis/extract/file_facts.hpp"
#include "analysis/grammars.hpp"
#include "analysis/parse/enum_macros.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Lines = std::vector<std::string>;

const Lines kLanguages{"objc", "c", "cpp"};

parse::TreeHandle tree_of(const std::string& language, std::string_view source) {
    return parse::parse({.language = find_grammar(language)->language,
                         .bytes = source,
                         .old_tree = nullptr,
                         .included_ranges = {}},
                        {})
        .value();
}

/// `kind qualified name`, and what stands in the file at the name's own bytes.
Lines defs(const std::string& language, const std::string& source) {
    const auto f = test::extract(language, source);
    Lines out;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        const auto at = f.defs.name_range[d].bytes;
        EXPECT_EQ(source.substr(at.begin, at.end - at.begin), f.str(f.defs.name[d]));
        out.push_back(std::string(extract::to_string(f.defs.kind[d])) + " " +
                      std::string(f.str(f.defs.qualified_name[d])));
    }
    return out;
}

Lines members(const std::string& language) {
    const std::string sep = language == "cpp" ? "::" : ".";
    return {"enum State", "enum_member State" + sep + "StateOn",
            "enum_member State" + sep + "StateOff"};
}

std::string edges(const std::map<std::string, std::string>& files) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, files);
    return test::reference_edges(g);
}

TEST(EnumMacros, EachOfThemIsAnEnumWithItsMembers) {
    for (const std::string& language : kLanguages) {
        for (const std::string macro :
             {"NS_ENUM", "NS_OPTIONS", "NS_CLOSED_ENUM", "NS_ERROR_ENUM", "CF_ENUM", "CF_OPTIONS",
              "CF_CLOSED_ENUM", "CF_ERROR_ENUM"}) {
            for (const std::string body :
                 {"{ StateOn, StateOff }", "{ StateOn = 1, StateOff = 1 << 1, }",
                  "{\n    StateOn, // on\n#ifdef A\n    StateOff = StateOn,\n#endif\n}"}) {
                const auto source = "typedef " + macro + "(NSInteger, State) " + body + ";\n";
                EXPECT_EQ(defs(language, source), members(language)) << language << ": " << source;
                EXPECT_FALSE(ts_node_has_error(ts_tree_root_node(tree_of(language, source).get())))
                    << language << ": " << source;
            }
        }
    }
}

// The code around it is read as it was, whatever the macro is spelled over.
TEST(EnumMacros, WhatIsWrittenAroundTheNameIsNoPartOfIt) {
    for (const std::string& language : kLanguages) {
        for (const std::string source :
             {"typedef NS_ENUM(unsigned int, State) { StateOn, StateOff };",
              "typedef\nNS_ENUM ( NSInteger /* n */,\n  State )\n{ StateOn, StateOff };",
              "typedef NS_ENUM(NSInteger, State) { StateOn, StateOff } NS_SWIFT_NAME(Shop.State);",
              "typedef NS_ENUM(NSInteger, State) { StateOn, StateOff }\n"
              "    API_AVAILABLE(ios(11.0), macos(10.13)) NS_REFINED;",
              "typedef NS_ENUM(NSInteger, State) { StateOn NS_SWIFT_NAME(on) = 1,\n"
              "    StateOff API_AVAILABLE(ios(11.0)) };",
              "typedef NS_ENUM(NSInteger, State) { StateOn = 1 NS_SWIFT_NAME(on),\n"
              "    StateOff = StateOn NS_SWIFT_NAME(off) };",
              "typedef NS_ENUM(\r\nNSInteger, // its type\r\n State\r\n) { StateOn, StateOff };",
              "typedef NS_ENUM(__typeof__((int[]){1, 2}), State) { StateOn, StateOff };",
              "typedef NS_ENUM(__typeof__(sizeof(struct { int x[2]; })), State) "
              "{ StateOn, StateOff };"}) {
            EXPECT_EQ(defs(language, source + "\n"), members(language)) << language << source;
            EXPECT_FALSE(ts_node_has_error(ts_tree_root_node(tree_of(language, source).get())))
                << language << ": " << source;
        }
    }
}

TEST(EnumMacros, OneThatIsNotFinishedLeavesTheNextAlone) {
    for (const std::string broken :
         {"typedef NS_ENUM(int);", "typedef NS_ENUM(int;", "typedef NS_ENUM(int) ",
          "typedef NS_ENUM(int {", "typedef NS_ENUM(int }", "typedef NS_ENUM(int, Two Words)",
          "typedef NS_ENUM(__typeof__(int;", "typedef NS_ENUM(__typeof__(int[2)), Bad) { No };"}) {
        const auto source = broken + "\ntypedef NS_OPTIONS(int, Good) { Yes };\n";
        const auto spans = parse::enum_macros(source);
        const auto name = source.find("Good");
        EXPECT_TRUE(std::ranges::none_of(spans, [&](const auto& at) {
            return at.begin <= name && name < at.end;
        })) << broken;
        EXPECT_TRUE(std::ranges::any_of(spans, [&](const auto& at) {
            return source.substr(at.begin, at.end - at.begin).find("NS_OPTIONS") !=
                   std::string::npos;
        })) << broken;
    }
}

// `ON_A API_X API_Y` starts with a macro where a declaration may start, and here with a value.
TEST(EnumMacros, AValueInCapitalsIsNoMacroOfADeclaration) {
    const std::string source =
        "typedef NS_ENUM(long, State) { ON_A API_X API_Y = 1, OFF_B, };\nAPI void f(void);\n";
    for (const std::string& language : {std::string("c"), std::string("cpp")}) {
        const auto found = defs(language, source);
        ASSERT_EQ(found.size(), 4U) << language;
        EXPECT_TRUE(found[2].ends_with("OFF_B")) << language;
        EXPECT_EQ(found[3], "function f") << language;
        EXPECT_FALSE(ts_node_has_error(ts_tree_root_node(tree_of(language, source).get())))
            << language;
    }
}

TEST(EnumMacros, OneWithNoNameHoldsItsMembersAsAnEnumWithNoNameDoes) {
    for (const std::string& language : kLanguages) {
        EXPECT_EQ(defs(language, "NS_ENUM(NSInteger) { StateOn, StateOff };\n"),
                  defs(language, "enum { StateOn, StateOff };\n"))
            << language;
        EXPECT_EQ(defs(language, "typedef NS_ENUM(NSInteger) { StateOn, StateOff } State;\n"),
                  members(language))
            << language;
    }
}

TEST(EnumMacros, WhatIsNoneIsLeftAsItIs) {
    for (const std::string_view source :
         {"typedef NS_ENUM(NSInteger, State);", "NS_ENUM(NSInteger, State", "NS_ENUM",
          "#define NS_ENUM(type, name) enum name : type name; enum name : type\n",
          "// typedef NS_ENUM(NSInteger, State) { A };\n",
          "const char *s = \"typedef NS_ENUM(NSInteger, State) { A };\";",
          "typedef MY_ENUM(NSInteger, State) { A };", "int n = NS_ENUM(1, 2);",
          "typedef NS_ENUM(NSInteger, a, b) { A };", "typedef NS_ENUM(NSInteger, 3) { A };",
          "typedef NS_ENUM() { A };", "typedef NS_ENUM(NSInteger; State) { A };"}) {
        EXPECT_EQ(parse::enum_macros(source).size(), 0U) << source;
    }
}

// A body that is not closed, or not closed yet: what is there is read.
TEST(EnumMacros, OneBeingTypedIsReadAsFarAsItGoes) {
    const std::string whole =
        "typedef NS_ENUM(NSInteger, State) { StateOn API(1) = 1, StateOff } API(2);\n";
    for (std::size_t n = 0; n <= whole.size(); ++n) {
        const auto source = whole.substr(0, n);
        std::uint32_t last = 0;
        for (const auto at : parse::enum_macros(source)) {
            EXPECT_LE(last, at.begin) << source;
            EXPECT_LT(at.begin, at.end) << source;
            last = at.end;
        }
        EXPECT_LE(last, source.size()) << source;
        (void)tree_of("objc", source);
    }
}

// The macro is a use where the C family has uses, and what the values are based on too.
TEST(EnumMacros, TheMacroAndTheTypeAreUsesInC) {
    const auto f = test::extract(
        "c", "typedef long Bits;\ntypedef NS_ENUM(Bits, State) { StateOn API(1) } LATER;\n");
    Lines names;
    for (const auto name : f.refs.name) {
        names.emplace_back(f.str(name));
    }
    EXPECT_EQ(names, (Lines{"NS_ENUM", "Bits", "API", "LATER"}));
}

// `State s;` needs the typedef: without one only `enum State` names it.
TEST(EnumMacros, AHeaderSharesItWithC) {
    EXPECT_EQ(edges({{"state.h", "typedef NS_ENUM(long, State) { StateOn, StateOff };\n"},
                     {"a.c", "#include \"state.h\"\n"
                             "int on(State s) { return s == StateOn; }\n"}}),
              "a.c -imports[resolved]-> state.h\n"
              "a.c:on -reads[resolved]-> state.h:State.StateOn\n"
              "a.c:on -references[resolved]-> state.h:State\n");
}

// An edit in the macro can change what the body is: the tree is the one of the text.
TEST(EnumMacros, AnEditParsesAsAFreshText) {
    auto doc = parse::InteractiveTree::open(
        find_grammar("objc")->language,
        "typedef NS_ENUM(NSInteger, State) { StateOn, StateOff };\nvoid f(void);\n", {});
    ASSERT_TRUE(doc);
    auto& tree = doc.value();
    for (const std::string_view macro : {"NX_ENUM", "NS_ENUM"}) {
        ASSERT_TRUE(tree.apply({.begin = 8, .end = 15, .replacement = macro}, {}));
        EXPECT_TRUE(parse::trees_equal(ts_tree_root_node(tree.tree()),
                                       ts_tree_root_node(tree_of("objc", tree.text()).get())))
            << tree.text();
    }
    EXPECT_EQ(tree.divergences(), 0U);
}

} // namespace
