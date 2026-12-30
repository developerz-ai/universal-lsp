// Code pattern → tree-sitter query: exact shape, $X captures (equal names
// must bind equal text), $$$ runs, statement wrappers for languages whose top
// level holds no expressions, a named error for a pattern that is not code,
// and the inside / has / not rules that filter matches.
#include "engine/edit/structural_rewrite.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/index/structural.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <stop_token>
#include <tuple>

namespace {

using ulsp::indexer::PatternError;
using ulsp::indexer::StructuralPattern;

const ulsp::analysis::parse::Language& lang(std::string_view id) {
    const auto* l = ulsp::analysis::parse::LanguageRegistry::builtin().find_by_name(id);
    EXPECT_NE(l, nullptr) << id;
    return *l;
}

std::vector<StructuralPattern::Match> find(std::string_view id, std::string_view pattern,
                                           std::string_view text) {
    const StructuralPattern p(lang(id), pattern);
    return p.find(text, 100, std::stop_token{});
}

TEST(EngineStructural, ExactCallShapeWithACapture) {
    const auto m = find("typescript", "foo($X)", "foo(1);\nfoo(1, 2);\nbar(3);\nfoo(a.b);\n");
    ASSERT_EQ(m.size(), 2U);
    EXPECT_EQ(m[0].start_line, 0U);
    ASSERT_EQ(m[0].bindings.size(), 1U);
    EXPECT_EQ(m[0].bindings[0].name, "X");
    EXPECT_EQ(m[0].bindings[0].text, "1");
    EXPECT_EQ(m[1].bindings[0].text, "a.b");
}

TEST(EngineStructural, RunsMatchAnyNumberOfNodes) {
    EXPECT_EQ(find("typescript", "foo($$$)", "foo();\nfoo(1);\nfoo(1, 2, 3);\nbar();\n").size(),
              3U);
    EXPECT_EQ(find("typescript", "foo($X, $$$REST)", "foo();\nfoo(1);\nfoo(1, 2, 3);\n").size(),
              2U);
}

TEST(EngineStructural, RepeatedMetavariablesMustBindEqualText) {
    const auto m = find("python", "$A == $A", "x == x\nx == y\nf(1) == f(1)\n");
    ASSERT_EQ(m.size(), 2U);
    EXPECT_EQ(m[0].bindings[0].text, "x");
    EXPECT_EQ(m[1].bindings[0].text, "f(1)");
}

TEST(EngineStructural, OperatorsAreLiteral) {
    EXPECT_EQ(find("python", "$A + 1", "x + 1\nx - 1\ny + 2\n").size(), 1U);
}

TEST(EngineStructural, GoStatementsAreWrappedInAFunction) {
    const auto m =
        find("go", "fmt.Println($X)",
             "package main\n\nfunc main() {\n\tfmt.Println(\"hi\")\n\tlog.Println(1)\n}\n");
    ASSERT_EQ(m.size(), 1U);
    EXPECT_EQ(m[0].start_line, 3U);
    EXPECT_EQ(m[0].bindings[0].text, "\"hi\"");
}

TEST(EngineStructural, AnExpressionIsOneWhereItsLanguageHasNone) {
    struct Case {
        std::string_view language;
        std::string_view pattern;
        std::string_view text;
        std::size_t matches;
    };

    for (const Case& c : {
             Case{"c", "foo($$$)", "int foo(int);\nint bar() {\n  foo(1);\n  return foo(2);\n}\n",
                  2},
             Case{"cpp", "make($$$)", "Row make();\nvoid a() {\n  auto r = make();\n}\n", 1},
             Case{"cpp", "$X.grade()", "void a(Row r) {\n  r.grade();\n  s.other();\n}\n", 1},
             Case{"java", "$X.grade()", "class A {\n  void a() {\n    r.grade();\n  }\n}\n", 1},
             Case{"csharp", "Make($$$)", "class A {\n  void B() {\n    var r = Make(1);\n  }\n}\n",
                  1},
             Case{"php", "app($$$)", "<?php\nfunction h() {\n  return app(1)->go();\n}\n", 1},
             Case{"php", "$x = 1;", "<?php\n$x = 1;\n", 1},
             Case{"c", "foo($X);", "int bar() {\n  foo(1);\n  return foo(2);\n}\n", 1},
             Case{"java", "int size() { return 1; }", "class A {\n  int size() { return 1; }\n}\n",
                  1},
         }) {
        EXPECT_EQ(find(c.language, c.pattern, c.text).size(), c.matches)
            << c.language << ": " << c.pattern;
    }
}

TEST(EngineStructural, WhatNothingCanMatchIsRefused) {
    // All of it is text to the template's grammar, so `$X` is no node of it.
    EXPECT_THROW(find("vue", "foo($X)", "<template>foo(1)</template>\n"), PatternError);
    EXPECT_THROW(find("php", "foo($$$", "<?php foo(1);\n"), PatternError);
}

TEST(EngineStructural, TheQueryIsShownForDebugging) {
    const StructuralPattern p(lang("typescript"), "foo($X)");
    EXPECT_EQ(p.root_type(), "call_expression");
    EXPECT_NE(p.query_source().find("(#eq? @_c0 \"foo\")"), std::string::npos) << p.query_source();
}

TEST(EngineStructural, APatternThatIsNotCodeIsANamedError) {
    EXPECT_THROW(StructuralPattern(lang("python"), "def ((("), PatternError);
    EXPECT_THROW(StructuralPattern(lang("python"), "   "), PatternError);
}

// Half of a statement is what an agent types first: `except: pass`, `else { return $X }`.
TEST(EngineStructural, APartOfAStatementIsToldToBringItsStatement) {
    try {
        const StructuralPattern pattern(lang("python"), "except Exception:\n    pass");
        FAIL() << "accepted";
    } catch (const PatternError& e) {
        EXPECT_NE(e.fix().find("the statement around it"), std::string::npos) << e.fix();
    }
    EXPECT_EQ(find("python", "try:\n    $$$\nexcept Exception:\n    pass",
                   "try:\n    a()\n    b()\nexcept Exception:\n    pass\n")
                  .size(),
              1U);
}

using ulsp::indexer::StructuralRuleSpec;

StructuralRuleSpec inside(std::string pattern) {
    StructuralRuleSpec spec;
    spec.inside = std::move(pattern);
    return spec;
}

StructuralRuleSpec has(std::string pattern) {
    StructuralRuleSpec spec;
    spec.has = std::move(pattern);
    return spec;
}

StructuralRuleSpec not_inside(std::string pattern) {
    StructuralRuleSpec spec;
    spec.not_inside = std::move(pattern);
    return spec;
}

StructuralRuleSpec not_has(std::string pattern) {
    StructuralRuleSpec spec;
    spec.not_has = std::move(pattern);
    return spec;
}

std::vector<std::string> kept(std::string_view pattern,
                              const ulsp::indexer::StructuralRuleSpec& spec, std::string_view text,
                              std::size_t limit = 100) {
    const StructuralPattern p(lang("typescript"), pattern);
    const ulsp::indexer::StructuralRules rules(lang("typescript"), spec);
    std::vector<std::string> out;
    for (const auto& m : rules.find(p, text, limit, std::stop_token{})) {
        out.emplace_back(text.substr(m.start_byte, m.end_byte - m.start_byte));
    }
    return out;
}

constexpr std::string_view kNested = "function a() { foo(1); }\n"
                                     "class K { m() { foo(2); foo(bar(3)); } }\n"
                                     "foo(4);\n";

TEST(EngineStructuralRules, InsideKeepsMatchesEnclosedByTheRule) {
    using V = std::vector<std::string>;
    EXPECT_EQ(kept("foo($X)", inside("class $C { $$$ }"), kNested), (V{"foo(2)", "foo(bar(3))"}));
    EXPECT_EQ(kept("foo($X)", not_inside("class $C { $$$ }"), kNested), (V{"foo(1)", "foo(4)"}));
}

TEST(EngineStructuralRules, HasKeepsMatchesEnclosingTheRule) {
    using V = std::vector<std::string>;
    EXPECT_EQ(kept("foo($X)", has("bar($Y)"), kNested), (V{"foo(bar(3))"}));
    EXPECT_EQ(kept("foo($X)", not_has("bar($Y)"), kNested), (V{"foo(1)", "foo(2)", "foo(4)"}));
}

TEST(EngineStructuralRules, EveryRuleMustHoldAndANodeIsNotInsideItself) {
    using V = std::vector<std::string>;
    StructuralRuleSpec class_without_bar = inside("class $C { $$$ }");
    class_without_bar.not_has = "bar($Y)";
    EXPECT_EQ(kept("foo($X)", class_without_bar, kNested), (V{"foo(2)"}));
    EXPECT_TRUE(kept("foo($X)", inside("foo($Y)"), kNested).empty());
    EXPECT_TRUE(kept("foo($X)", has("foo($Y)"), kNested).empty());
    EXPECT_EQ(kept("foo($X)", inside("foo($Y)"), "foo(foo(1));\n"), (V{"foo(1)"}));
}

// A call that is a whole statement spans the statement's bytes: only syntax
// ancestry tells the two apart (PR #288 review). Without a semicolon the
// TypeScript statement `foo()` and its call are byte-for-byte the same span.
TEST(EngineStructuralRules, InsideIsAncestryNotADifferenceOfSpans) {
    using V = std::vector<std::string>;
    EXPECT_EQ(kept("foo()", inside("foo();"), "foo()\n"), (V{"foo()"}));
    EXPECT_TRUE(kept("foo()", not_inside("foo();"), "foo()\n").empty());
    // The statement has the call; the call does not have itself.
    EXPECT_EQ(kept("foo();", has("foo()"), "foo()\n"), (V{"foo()"}));
    EXPECT_TRUE(kept("foo()", has("foo()"), "foo()\n").empty());
    EXPECT_TRUE(kept("foo()", inside("foo()"), "foo()\n").empty());
}

// Rule matches are indexed, not scanned per match: the answers on a file of
// many matches and many rule matches are those of the nested cases above.
TEST(EngineStructuralRules, ManyMatchesAgainstManyRuleMatches) {
    std::string text;
    for (int i = 0; i < 3000; ++i) {
        text += "foo(1);\n";
    }
    text += "foo(bar(2));\n";
    for (int i = 0; i < 3000; ++i) {
        text += "bar(1);\n";
    }
    EXPECT_EQ(kept("foo($X)", not_has("bar($Y)"), text, 100000).size(), 3000U);
    EXPECT_EQ(kept("foo($X)", has("bar($Y)"), text, 100000),
              (std::vector<std::string>{"foo(bar(2))"}));
    EXPECT_EQ(kept("bar($X)", inside("foo($Y)"), text, 100000),
              (std::vector<std::string>{"bar(2)"}));
    EXPECT_EQ(kept("bar($X)", not_inside("foo($Y)"), text, 100000).size(), 3000U);
    EXPECT_EQ(kept("foo($X)", not_has("bar($Y)"), text, 1), (std::vector<std::string>{"foo(1)"}));
}

// Depths come from one walk of the tree, not a climb to the root per match:
// on calls nested 2000 deep each match is one level below the last, every
// one has the innermost `bar` and all but the outermost are inside a `foo`.
TEST(EngineStructuralRules, DeepNestingKeepsEveryAncestorAndDescendant) {
    constexpr std::size_t deep = 2000;
    std::string text;
    for (std::size_t i = 0; i < deep; ++i) {
        text += "foo(";
    }
    text += "bar()" + std::string(deep, ')') + ";\n";
    const StructuralPattern p(lang("typescript"), "foo($$$)");
    const auto all = p.find(text, 100000, std::stop_token{});
    ASSERT_EQ(all.size(), deep);
    for (std::size_t i = 1; i < all.size(); ++i) {
        EXPECT_EQ(all[i].depth - all[i - 1].depth, all[1].depth - all[0].depth) << i;
        EXPECT_GT(all[i].depth, all[i - 1].depth) << i;
    }
    EXPECT_EQ(kept("foo($$$)", has("bar()"), text, 100000).size(), deep);
    EXPECT_TRUE(kept("foo($$$)", not_has("bar()"), text, 100000).empty());
    EXPECT_EQ(kept("foo($$$)", inside("foo($$$)"), text, 100000).size(), deep - 1);
    EXPECT_EQ(kept("foo($$$)", not_inside("foo($$$)"), text, 1).size(), 1U);
}

// Nested candidates bind overlapping text: 300 `foo` calls around one 200 KiB
// string bind it 300 times over. Only the matches returned get their text
// copied — counted in bytes, with `limit: 1` one binding, not 60 MiB of them.
TEST(EngineStructuralRules, BindingTextIsCopiedOnlyForTheMatchesReturned) {
    constexpr std::size_t deep = 300;
    const std::string payload(200U * 1024U, 'x');
    std::string text;
    for (std::size_t i = 0; i < deep; ++i) {
        text += "foo(";
    }
    text += "bar(\"" + payload + "\")" + std::string(deep, ')') + ";\n";
    const StructuralPattern p(lang("typescript"), "foo($X)");
    const ulsp::indexer::StructuralRules rules(lang("typescript"), has("bar($Y)"));

    std::size_t copied = 0;
    const auto one = rules.find(p, text, 1, std::stop_token{}, &copied);
    ASSERT_EQ(one.size(), 1U);
    ASSERT_EQ(one[0].bindings.size(), 1U);
    EXPECT_EQ(one[0].bindings[0].name, "X");
    EXPECT_EQ(one[0].bindings[0].text,
              text.substr(one[0].bindings[0].start_byte,
                          one[0].bindings[0].end_byte - one[0].bindings[0].start_byte));
    EXPECT_GT(one[0].bindings[0].text.size(), payload.size());
    EXPECT_EQ(copied, one[0].bindings[0].text.size());
    EXPECT_LT(copied, text.size()) << "one binding of the one match returned";

    const auto three = rules.find(p, text, 3, std::stop_token{}, &copied);
    ASSERT_EQ(three.size(), 3U);
    EXPECT_LT(copied, 3 * text.size());
    EXPECT_GT(copied, 3 * payload.size());

    // No rules: the limit already bounds what is collected.
    const ulsp::indexer::StructuralRules none(lang("typescript"), StructuralRuleSpec{});
    EXPECT_EQ(none.find(p, text, 2, std::stop_token{}, &copied).size(), 2U);
    EXPECT_LT(copied, 2 * text.size());
}

// A search cut short answers nothing: a negated rule whose query did not run
// would otherwise read as "no such node" and keep every match.
TEST(EngineStructuralRules, AStoppedSearchReturnsNoUnverifiedMatch) {
    std::stop_source stop;
    stop.request_stop();
    const StructuralPattern p(lang("typescript"), "foo($X)");
    for (const auto& spec : {not_has("bar($Y)"), not_inside("class $C { $$$ }"), has("bar($Y)"),
                             StructuralRuleSpec{}}) {
        const ulsp::indexer::StructuralRules rules(lang("typescript"), spec);
        EXPECT_TRUE(rules.find(p, kNested, 100, stop.get_token()).empty()) << rules.describe();
    }
}

TEST(EngineStructuralRules, TheLimitCountsKeptMatchesAndNoRulesKeepsAll) {
    using V = std::vector<std::string>;
    EXPECT_EQ(kept("foo($X)", not_inside("function $F() { $$$ }"), kNested, 2),
              (V{"foo(2)", "foo(bar(3))"}));
    EXPECT_EQ(kept("foo($X)", StructuralRuleSpec{}, kNested).size(), 4U);
    EXPECT_EQ(kept("foo($X)", StructuralRuleSpec{}, kNested, 1), (V{"foo(1)"}));
}

TEST(EngineStructuralRules, ARuleThatIsNotCodeNamesTheRule) {
    try {
        const ulsp::indexer::StructuralRules rules(lang("typescript"), not_has("foo((("));
        FAIL() << "accepted";
    } catch (const PatternError& e) {
        EXPECT_NE(e.problem().find("rule `not has`"), std::string::npos) << e.problem();
    }
    StructuralRuleSpec both = inside("f($A)");
    both.not_has = "g($B)";
    const ulsp::indexer::StructuralRules rules(lang("typescript"), both);
    EXPECT_EQ(rules.describe(), "inside `f($A)`; not has `g($B)`");
}

// The prefilter is sound: whatever the parser finds, the byte search let
// through. Checked on every pattern against every text, matching or not.
TEST(EngineStructuralPrefilter, NeverDropsATrueMatch) {
    struct Case {
        std::string_view lang;
        std::vector<std::string_view> patterns;
        std::vector<std::string_view> texts;
    };

    const std::vector<Case> cases{
        {"typescript",
         {"foo($X)", "foo($$$)", "$A == $A", "$O.get($K)", "console.log(\"a\\tb\")", "f(\"é😀\")",
          "class $C { $$$ }", "$X", "return $X + 1", "new Map()", "a.b.c($X)", "x = `t`",
          "foo(/* why */ $X)"},
         {kNested, "foo(1);\r\nfoo(2)\r\n", "const s = store.get(key);\n",
          "console.log(\"a\\tb\");\n", "f(\"é😀\");\nf(\"e\");\n", "x == x; x == y;\n",
          "function g() { return n + 1; }\n", "new Map(); new Set();\n", "a.b.c(1); a.b.d(2);\n",
          "x = `t`;\n", "foo(/* other */ 3);\n", "", "// foo(1)\n", "const foo = \"foo(1)\";\n",
          "foo(1"}},
        {"python",
         {"$A == None", "$S.get($$$)", "print(\"hi\")", "def $F($$$):\n    return 1", "x = 'a\\n'",
          "$A + 1"},
         {"if x == None:\n    pass\n", "v = store.get('k', 1)\n", "print(\"hi\")\nprint('hi')\n",
          "def f(a):\n    return 1\n\n\ndef g():\n    return 2\n", "x = 'a\\n'\n", "y = z + 1\n",
          "# print(\"hi\")\n", ""}},
        {"go",
         {"fmt.Println($X)", "$A := $B", "return nil"},
         {"package main\n\nfunc main() {\n\tfmt.Println(\"hi\")\n\tx := 1\n\t_ = x\n}\n",
          "package p\n\nfunc f() error {\n\treturn nil\n}\n", "package p\n"}},
    };
    std::size_t matched = 0;
    std::size_t skipped = 0;
    for (const auto& c : cases) {
        for (const auto pattern : c.patterns) {
            const StructuralPattern p(lang(c.lang), pattern);
            for (const auto text : c.texts) {
                const bool found = !p.find(text, 100, std::stop_token{}).empty();
                matched += found ? 1U : 0U;
                skipped += p.may_match(text) ? 0U : 1U;
                EXPECT_TRUE(!found || p.may_match(text))
                    << "`" << pattern << "` matches but the prefilter drops:\n"
                    << text;
            }
        }
    }
    EXPECT_GT(matched, 20U) << "the cases must exercise real matches";
    EXPECT_GT(skipped, 100U) << "and the prefilter must spare parses";
}

TEST(EngineStructuralPrefilter, TheLiteralsAreTheLeafTextsTheQueryCompares) {
    using V = std::vector<std::string>;
    EXPECT_EQ(StructuralPattern(lang("typescript"), "store.get($K)").literals(),
              (V{"store", "get"}));
    EXPECT_EQ(StructuralPattern(lang("typescript"), "f(f($X))").literals(), (V{"f"}));
    EXPECT_TRUE(StructuralPattern(lang("typescript"), "$A == $B").literals().empty());
    const StructuralPattern p(lang("typescript"), "store.get($K)");
    EXPECT_TRUE(p.may_match("// get the store")); // true proves nothing
    EXPECT_FALSE(p.may_match("store.set(k, v);"));
    EXPECT_TRUE(StructuralPattern(lang("typescript"), "$A == $B").may_match(""));
}

// One parse for a pattern and its rules answers what a parse per rule did.
// Every rule alone in each of the four slots, then every pair of rules once
// (the slots rotating): compiling a pattern is the cost, so the reference
// compiles each rule once and the pairs are not repeated per slot.
TEST(EngineStructuralRules, OneParseAnswersWhatAParsePerRuleDid) {
    using Node = std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>; // start, end, depth
    using Ranges = std::vector<Node>;
    const std::vector<std::string> rules{"class $C { $$$ }", "bar($Y)", "function $F() { $$$ }",
                                         "absent($Z)", "foo($Y)"};
    const std::vector<std::string_view> texts{kNested, "foo(foo(bar(1)));\n", "bar(2);\n", ""};
    const auto ranges = [](const std::vector<StructuralPattern::Match>& matches) {
        Ranges out;
        for (const auto& m : matches) {
            out.emplace_back(m.start_byte, m.end_byte, m.depth);
        }
        return out;
    };
    const StructuralPattern p(lang("typescript"), "foo($X)");
    // A parse per pattern: the main pattern's and each rule's matches per text.
    std::vector<Ranges> main;
    std::vector<std::vector<Ranges>> others(rules.size());
    for (const auto text : texts) {
        main.push_back(ranges(p.find(text, 1000, std::stop_token{})));
    }
    for (std::size_t r = 0; r < rules.size(); ++r) {
        const StructuralPattern rule(lang("typescript"), rules[r]);
        for (const auto text : texts) {
            others[r].push_back(ranges(rule.find(text, 1000, std::stop_token{})));
        }
    }

    struct Slot {
        std::string StructuralRuleSpec::*field;
        bool within;
        bool negated;
    };

    const std::array<Slot, 4> slots{{{&StructuralRuleSpec::inside, true, false},
                                     {&StructuralRuleSpec::has, false, false},
                                     {&StructuralRuleSpec::not_inside, true, true},
                                     {&StructuralRuleSpec::not_has, false, true}}};
    const auto filter = [&](Ranges& kept, std::size_t rule, const Slot& slot, std::size_t text) {
        std::erase_if(kept, [&](const auto& m) {
            const bool holds = std::ranges::any_of(others[rule][text], [&](const Node& o) {
                const auto& [outer_start, outer_end, outer_depth] = slot.within ? o : m;
                const auto& [inner_start, inner_end, inner_depth] = slot.within ? m : o;
                return outer_start <= inner_start && inner_end <= outer_end &&
                       outer_depth < inner_depth; // an ancestor, whatever the spans
            });
            return holds == slot.negated;
        });
    };
    std::size_t checked = 0;
    const auto check = [&](std::vector<std::pair<std::size_t, std::size_t>> rule_in_slot) {
        StructuralRuleSpec spec;
        for (const auto& [rule, slot] : rule_in_slot) {
            spec.*slots[slot].field = rules[rule];
        }
        const ulsp::indexer::StructuralRules compiled(lang("typescript"), spec);
        for (std::size_t t = 0; t < texts.size(); ++t) {
            Ranges expected = main[t];
            for (const auto& [rule, slot] : rule_in_slot) {
                filter(expected, rule, slots[slot], t);
            }
            EXPECT_EQ(ranges(compiled.find(p, texts[t], 1000, std::stop_token{})), expected)
                << compiled.describe() << "\n"
                << texts[t];
            ++checked;
        }
    };
    for (std::size_t r = 0; r < rules.size(); ++r) {
        for (std::size_t slot = 0; slot < slots.size(); ++slot) {
            check({{r, slot}});
        }
    }
    // Pairs: one rule in an inside slot (0 or 2), the other in a has slot (1 or 3).
    for (std::size_t a = 0; a < rules.size(); ++a) {
        for (std::size_t b = 0; b < rules.size(); ++b) {
            check({{a, ((a + b) % 2) * 2}, {b, ((a + b / 2) % 2) * 2 + 1}});
        }
    }
    EXPECT_EQ(checked, (rules.size() * 4 + rules.size() * rules.size()) * texts.size());
}

std::string rewrite(std::string_view id, std::string_view pattern, std::string_view replacement,
                    const std::string& text) {
    const StructuralPattern p(lang(id), pattern);
    return ulsp::edit::apply_edits(
        text, ulsp::edit::structural_rewrite(p, replacement, text, std::stop_token{}));
}

TEST(EngineStructuralRewrite, SubstitutesTheBindingsIntoEveryMatch) {
    EXPECT_EQ(rewrite("typescript", "foo($X)", "bar($X, true)", "foo(1);\nfoo(a.b);\nbaz(2);\n"),
              "bar(1, true);\nbar(a.b, true);\nbaz(2);\n");
    EXPECT_EQ(rewrite("python", "$A == None", "$A is None", "if x == None:\n    pass\n"),
              "if x is None:\n    pass\n");
    EXPECT_EQ(rewrite("python", "$A == $A", "True", "y = f(1) == f(1)\n"), "y = True\n");
    EXPECT_EQ(rewrite("typescript", "foo($X)", "$X", "bar();\n"), "bar();\n") << "no match";
}

TEST(EngineStructuralRewrite, NestedMatchesRewriteTheOutermostOnce) {
    EXPECT_EQ(rewrite("typescript", "foo($X)", "bar($X)", "foo(foo(1));\n"), "bar(foo(1));\n");
}

TEST(EngineStructuralRewrite, TheTemplateMayUseOnlyWhatThePatternBinds) {
    const StructuralPattern p(lang("typescript"), "foo($X)");
    EXPECT_THROW(ulsp::edit::structural_rewrite(p, "bar($Y)", "foo(1);", std::stop_token{}),
                 PatternError);
    const StructuralPattern runs(lang("typescript"), "foo($$$ARGS)");
    EXPECT_THROW(ulsp::edit::structural_rewrite(runs, "bar($$$ARGS)", "foo(1);", std::stop_token{}),
                 PatternError);
    EXPECT_EQ(p.metavariables(), std::vector<std::string>{"X"});
}

} // namespace
