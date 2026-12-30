// What bounds the walk, in every language with type rules: nesting too deep to
// read makes a type unknown, never a crash. That a node with thousands of
// children is read once per child, and nesting costs no more than the walk, is
// counted in work_test.cpp.
#include "../small_stack.hpp"
#include "analysis/parse/language_registry.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <utility>

namespace {

using namespace ulsp::analysis;

std::string repeated(std::string_view part, std::size_t times) {
    std::string out;
    for (std::size_t i = 0; i < times; ++i) {
        out += part;
    }
    return out;
}

/// `head`, then `open` and `close` around nothing `times` over.
std::string nested(const std::string& head, std::string_view open, std::string_view close,
                   std::size_t times) {
    return head + repeated(open, times) + repeated(close, times);
}

TEST(TypesLimits, DeepNestingIsUnknownNotACrash) {
    struct Case {
        std::string_view language, head, open, close;
        std::string_view tail = "\n"; // what closes `head`: an error node is not walked the same
    };

    // A shape per way the walk goes down that has a function of its own.
    const Case cases[] = {
        {"ruby", "class A\n", "class << self\n", "end\n", "end\n"},
        {"ruby", "class A\n", "private(", ")", "\nend\n"},
        {"ruby", "", "class A\n", "end\n"},
        {"ruby", "", "def f(x)\n", "end\n"},
        {"ruby", "", "f { |x| ", "}"},
        {"ruby", "a, ", "(a, ", "b)", " = 1\n"},
        {"ruby", "x = ", "[", "]"},
        {"ruby", "x = ", "(y || ", "z)"},
        {"python", "", "[", "]"},
        {"python", "x = ", "f(", ")"},
        {"python", "", "(a, ", "b)", " = 1\n"},
        {"python", "x: ", "list[int, ", "int]"},
        {"python", "", "{", "}"},
        {"python", "", "(a, ", "b)"},
        {"typescript", "let x: ", "Array<A | ", "A>"},
        {"typescript", "let ", "{ b, a: ", "{ c } }", " = d;\n"},
        {"typescript", "x = ", "class { a = 1 + ", "1 }"},
        {"typescript", "x = ", "() => (1, ", "1)"},
        {"tsx", "x = ", "<a>", "</a>"},
        {"lua", "x = ", "{", "}"},
        {"lua", "", "function f() ", "end "},
        {"go", "package p\nvar x ", "map[int]", "", "int\n"},
        {"go", "package p\nfunc f() ", "{", "}"},
        {"java", "class A { int x = 1 + ", "(1 + ", "1)", "; }\n"},
        {"java", "", "class A {", "}"},
        {"java", "class A { ", "Array<A, ", "A>", " x; }\n"},
        {"rust", "fn f() ", "{", "}"},
        {"rust", "", "mod a {", "}"},
        {"csharp", "", "class A {", "}"},
        {"csharp", "class A { object x = 1 + ", "(1 + ", "1)", "; }\n"},
        {"csharp", "class A { void F() { var ", "(y, ", "x)", " = 1; } }\n"},
        {"php", "<?php ", "{", "}"},
        {"php", "<?php [$a, ", "[$a, ", "$b]", "] = $c;\n"},
        {"php", "<?php $x = ", "new class { function f() { return 1 + ", "1; } }", ";\n"},
        {"kotlin", "", "class A {", "}"},
        {"kotlin", "val x = ", "(1 + ", "1)"},
        {"kotlin", "fun f() { ", "g { ", "}", "}\n"},
    };
    for (const auto& c : cases) {
        for (const std::size_t times : {50U, 1000U}) {
            auto text = nested(std::string(c.head), c.open, c.close, times);
            text += c.tail;
            const auto in = test::infer_text(c.language, text);
            EXPECT_FALSE(in.types->exhausted()) << c.language << " " << c.open << " x" << times;
        }
    }
}

TEST(TypesLimits, ARubyClassBodyGoesNoDeeperThanAnyOther) {
    // It overflowed the stack: the only way down that checked no limit.
    const auto text = nested("class A\n", "class << self\n", "end\n", 100000) + "end\n";
    EXPECT_FALSE(test::infer_text("ruby", text).types->exhausted());
}

TEST(TypesLimits, WhatIsTooDeepToReadMayHoldAWrite) {
    // The method deep inside is one nobody read: what `make` gives is unknown.
    const auto made = [](std::size_t times) {
        const std::string text = "class Store\nend\nclass A\n  def self.make = Store.new\n" +
                                 repeated("class << self\n", times) + "def make = 1\n" +
                                 repeated("end\n", times) + "end\nx = A.make\n";
        return test::type_at(test::infer_text("ruby", text), text, "x =");
    };
    EXPECT_EQ(made(0), "Store");
    EXPECT_EQ(made(1), "<none>") << "two definitions";
    EXPECT_EQ(made(2000), "<none>");
}

// redis-cli reads its options so, one `else if` for each of a hundred.
TEST(TypesLimits, AnElseIfIsNoDeeperThanTheIf) {
    struct Case {
        std::string_view language, head, tail;
    };

    for (const auto& c :
         {Case{"c", "struct Store { int n; };\nvoid f(struct Store *s, int a) {\n", "}\n"},
          Case{"typescript", "class Store { n = 1; }\nfunction f(s: Store, a: number) {\n", "}\n"},
          Case{"java", "class Store { int n; }\nclass A { void f(Store s, int a) {\n", "} }\n"},
          Case{"csharp", "class Store { int n; }\nclass A { void F(Store s, int a) {\n",
               "} }\n"}}) {
        const auto text = std::string(c.head) + "if (a == 1) { a = 2; }\n" +
                          repeated("else if (a == 3) { a = 4; }\n", 100) + "else { g(s); }\n" +
                          std::string(c.tail);
        EXPECT_EQ(test::type_at(test::infer_text(c.language, text), text, "s); }"), "Store")
            << c.language;
    }
}

/// `language`'s rules with the row for `node` changed by `change`, read over `text`.
bool reads(std::string_view language, const std::string& node,
           const std::function<void(types::NodeRule&)>& change, const std::string& text) {
    auto rules = *types::builtin_type_rules(language);
    const auto row = std::ranges::find(rules.nodes, node, &types::NodeRule::node);
    if (row == rules.nodes.end()) {
        ADD_FAILURE() << "no row for " << node;
        return false;
    }
    change(*row);
    auto tree = parse::parse({.language = test::language(language).ts_language(),
                              .bytes = text,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {})
                    .value();
    const types::RuleIndex index(std::move(rules), test::language(language).ts_language());
    return !types::infer(index, ts_tree_root_node(tree.get()), text,
                         {.budget = types::kDefaultBudget, .stop = {}})
                ->exhausted();
}

// A table a plugin may write, or one built any other way, never makes the walk
// read the first of nothing.
TEST(TypesLimits, ARowWhoseListsAreEmptyIsNoCrash) {
    // The plugin loader refuses this one (compile_rules); the walk does not trust that.
    EXPECT_TRUE(reads(
        "php", "conditional_expression",
        [](types::NodeRule& r) {
            ASSERT_FALSE(r.value.empty());
            std::vector<std::string>().swap(r.alternatives); // no storage: no stale first one
        },
        "<?php $x = $a ?: $b;\n"));
    // A `return` row on a node with no children: no first token to look at.
    EXPECT_TRUE(reads(
        "ruby", "identifier",
        [](types::NodeRule& r) {
            r.role = types::Role::return_;
            r.operators = {"return"};
        },
        "def f(x)\n  x\nend\n"));
}

// A list in a list in a list, by a name each: no node is deep, and what the function gives is.
TEST(TypesLimits, AListAsDeepAsItsFileIsLongIsNoCrash) {
    std::string text = "class Row {}\nfunction f() {\n  const a0 = [new Row()];\n";
    constexpr int kLists = 5'000;
    for (int i = 1; i < kLists; ++i) {
        text += "  const a" + std::to_string(i) + " = [a" + std::to_string(i - 1) + "];\n";
    }
    text += "  return a" + std::to_string(kLists - 1) + ";\n}\nconst got = f();\nconst n = 1;\n";
    test::on_a_stack_of(std::size_t{512} * 1024U, [&] {
        const auto in = test::infer_text("typescript", text);
        EXPECT_FALSE(in.types->exhausted());
        EXPECT_EQ(test::type_at(in, text, "n ="), "number");
    });
}

} // namespace
