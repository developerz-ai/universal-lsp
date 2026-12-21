// Rename pairing (issue #362): a definition's shape leaves its own name out,
// so `pair_moves` reports a renamed definition as one change. What it pairs is
// a report an agent acts on: never a guess between two candidates, never a
// trivial body, never a rename that also edited the text.
#include "engine/index/def_shape.hpp"
#include "engine/index/symbol_diff.hpp"

#include <gtest/gtest.h>

#include <ctime>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using analysis::extract::FileFacts;

constexpr char marker = '\x01';

TEST(EngineDefShape, ErasesEveryWholeIdentifierOccurrenceOfTheName) {
    EXPECT_EQ(indexer::erase_own_name("def fib(n):\n    return fib(n - 1) + fib(n - 2)\n", "fib"),
              std::string("def ") + marker + "(n):\n    return " + marker + "(n - 1) + " + marker +
                  "(n - 2)\n");
    // self.m() and a mention in a comment are the name too.
    EXPECT_EQ(indexer::erase_own_name("self.m() # m again", "m"),
              std::string("self.") + marker + "() # " + marker + " again");
}

// A member of something else that merely shares the name is not a self-reference:
// renaming `old` to `fetch` must not erase `client.fetch` on the new side only.
TEST(EngineDefShape, ErasesAMemberAccessOnlyThroughTheDefinitionsOwnReceiver) {
    for (const std::string_view self :
         {"self.m", "this.m", "this->m", "this?.m", "Self::m", "$this->m", "self::m", "static::m",
          "cls.m", "self:m", "self\n    .m", "this . m"}) {
        const std::string erased = indexer::erase_own_name(self, "m");
        EXPECT_EQ(erased.back(), marker) << self;
        EXPECT_EQ(erased.substr(0, erased.size() - 1), self.substr(0, self.size() - 1)) << self;
    }
    for (const std::string_view other :
         {"client.m", "client?.m", "obj->m", "Type::m", "super.m", "f().m", "xs[0].m",
          "client\n    .m", "conn:m", "client.self.m", "client.this->m", "this.client.m",
          "T<U>::m"}) {
        EXPECT_EQ(indexer::erase_own_name(other, "m"), other) << other;
    }
    // One access deep, on its own receiver only: a chain, a class name or the
    // global qualifier is kept (a missed pairing at worst, the same on both sides).
    for (const std::string_view other :
         {"this.self.m", "self.self.m", "C.m", "C::m", "ns::C::m", "return ::m", "::m"}) {
        EXPECT_EQ(indexer::erase_own_name(other, "m"), other) << other;
    }
    // Not member accesses: a Ruby symbol, a keyword argument, a ternary's arm.
    EXPECT_EQ(indexer::erase_own_name("send(:m) m: 1 a ? b : m", "m"),
              std::string("send(:") + marker + ") " + marker + ": 1 a ? b : " + marker);
}

TEST(EngineDefShape, KeepsIdentifiersThatOnlyContainTheName) {
    for (const std::string_view text :
         {"foo_bar", "xfoo", "foo1", "$foo", "foo$", "fooé", "éfoo", "FOO", "Foo"}) {
        EXPECT_EQ(indexer::erase_own_name(text, "foo"), text) << text;
    }
    EXPECT_EQ(indexer::erase_own_name("anything", ""), "anything");
    EXPECT_EQ(indexer::erase_own_name("", "foo"), "");
    // At either end of the text, and \r\n around it, byte-exact.
    EXPECT_EQ(indexer::erase_own_name("foo\r\n  foo", "foo"),
              std::string(1, marker) + "\r\n  " + marker);
    // A name ending in a non-identifier byte (Ruby `empty?`, C++ `operator+`).
    EXPECT_EQ(indexer::erase_own_name("def empty?; empty?; end", "empty?"),
              std::string("def ") + marker + "; " + marker + "; end");
}

/// One definition named `name`, the whole of `text`, its signature up to
/// the first ':' or '{', its name where `text` first spells it.
struct OneDef {
    FileFacts facts;
    std::string text;

    OneDef(std::string_view name, std::string text_) : text(std::move(text_)) {
        facts.strings = std::string(name);
        facts.defs.kind = {analysis::extract::DefKind::function};
        facts.defs.name = {{0, static_cast<std::uint32_t>(name.size())}};
        const auto end = static_cast<std::uint32_t>(text.size());
        const auto split = static_cast<std::uint32_t>(text.find_first_of(":{") + 1);
        facts.defs.range = {{{0, end}, 0, 0, 0, 0}};
        facts.defs.signature = {{0, split}};
        const auto at = static_cast<std::uint32_t>(text.find(name)); // the declared name
        facts.defs.name_range = {{{at, at + static_cast<std::uint32_t>(name.size())}, 0, 0, 0, 0}};
        facts.defs.parent = {analysis::extract::kNone};
    }

    /// The same, a member of class `owner` (a definition of its own, row 1).
    OneDef(std::string_view name, std::string text_, std::string_view owner)
        : OneDef(name, std::move(text_)) {
        facts.strings += owner;
        facts.defs.kind.push_back(analysis::extract::DefKind::class_);
        facts.defs.name.push_back(
            {static_cast<std::uint32_t>(name.size()), static_cast<std::uint32_t>(owner.size())});
        facts.defs.parent = {1, analysis::extract::kNone};
    }

    std::uint64_t shape() const { return indexer::def_shape(facts, 0, text); }
};

constexpr std::string_view body = "\n    total = 0\n    for item in items:\n"
                                  "        total += weigh(item)\n    return total\n";

TEST(EngineDefShape, IsTheSameAcrossARenameAndDiffersAfterAnEdit) {
    const OneDef before("weigh_all", "def weigh_all(items):" + std::string(body));
    const OneDef renamed("sum_weights", "def sum_weights(items):" + std::string(body));
    ASSERT_NE(before.shape(), 0U);
    EXPECT_EQ(before.shape(), renamed.shape());

    // A rename plus an edit is not a rename: one byte of the body changed.
    std::string edited_body(body);
    edited_body.replace(edited_body.find('0'), 1, "1");
    EXPECT_NE(before.shape(),
              OneDef("sum_weights", "def sum_weights(items):" + edited_body).shape());
    // Nor is a rename that changed the parameters.
    EXPECT_NE(before.shape(),
              OneDef("sum_weights", "def sum_weights(xs):" + std::string(body)).shape());
    // A recursive call follows the rename.
    const OneDef rec("walk", "def walk(node):\n    for child in node.children:\n"
                             "        walk(child)\n    visit(node)\n");
    EXPECT_EQ(rec.shape(), OneDef("traverse", "def traverse(node):\n    for child in "
                                              "node.children:\n        traverse(child)\n"
                                              "    visit(node)\n")
                               .shape());
}

TEST(EngineDefShape, ARenameOntoANameTheBodyAlreadyUsedPairs) {
    // `client.fetch` is another object's member on both sides.
    const std::string call = "\n    return client.fetch(first_argument, second_argument)\n";
    EXPECT_EQ(OneDef("old", "def old(first_argument, second_argument):" + call).shape(),
              OneDef("fetch", "def fetch(first_argument, second_argument):" + call).shape());
    // Through a chain whose head is another object, on both sides.
    const std::string chained = "\n    return client.self.fetch(first_argument, second_argument)\n";
    EXPECT_EQ(OneDef("old", "def old(first_argument, second_argument):" + chained).shape(),
              OneDef("fetch", "def fetch(first_argument, second_argument):" + chained).shape());
    // A parameter that shadows the class: `C.fetch` is kept on both sides.
    const auto shadowed = [](std::string_view name) {
        const std::string n(name);
        return n + "(C: Client) {\n    return C.fetch(first_argument, second_argument);\n}";
    };
    EXPECT_EQ(OneDef("old", shadowed("old"), "C").shape(),
              OneDef("fetch", shadowed("fetch"), "C").shape());
    // A header qualified by its owner: only the declared name is left out.
    for (const std::string_view owner : {"void Store::", "fun Store."}) {
        EXPECT_EQ(OneDef("load", std::string(owner) + "load() {" + std::string(body)).shape(),
                  OneDef("read", std::string(owner) + "read() {" + std::string(body)).shape())
            << owner;
    }
}

// The accepted trade-off: a self-call qualified by its class or by the global
// qualifier is kept, so that rename is a removal and an addition. A missed
// pairing, never a wrong one; telling which `C` or `::` it is needs scopes.
TEST(EngineDefShape, AQualifiedSelfCallIsAMissedPairingNotAGuess) {
    const auto through_class = [](std::string_view name) {
        const std::string n(name);
        return "static int " + n + "(int n) {\n    return n <= 1 ? 1 : n * C." + n +
               "(n - 1) + weigh(n);\n}";
    };
    EXPECT_NE(OneDef("Old", through_class("Old"), "C").shape(),
              OneDef("New", through_class("New"), "C").shape());
    const auto global = [](std::string_view name) {
        const std::string n(name);
        return "int " + n + "(int n) {\n    return ::" + n + "(n - 1) + helper(n) + weigh(n);\n}";
    };
    EXPECT_NE(OneDef("old", global("old")).shape(), OneDef("fresh", global("fresh")).shape());
}

// Constant work per occurrence: a long `this.self.self...` chain under a
// definition named `self` is linear (the per-test budget is the guard).
TEST(EngineDefShape, ALongReceiverChainIsLinear) {
    std::string chain = "this";
    for (int i = 0; i < 200000; ++i) {
        chain += ".self";
    }
    // `this.self` is the definition; every later `self` is a member of a member.
    EXPECT_EQ(indexer::erase_own_name(chain, "self"),
              std::string("this.") + marker + chain.substr(9));
}

TEST(EngineDefShape, TrivialBodiesHaveNoShape) {
    for (const std::string_view trivial :
         {"def f():\n    pass\n", "def f():\n    return 0\n", "function f() {}",
          "function f() { return null; }", "def f(self):\n    return self._value\n",
          "def f():", "def f(): \"\"\"Short doc.\"\"\"\n    pass\n"}) {
        EXPECT_EQ(OneDef("f", std::string(trivial)).shape(), 0U) << trivial;
    }
    // Exactly min_shape_bytes non-whitespace bytes after the signature pair.
    const std::string at_minimum(indexer::min_shape_bytes, 'x');
    EXPECT_NE(OneDef("f", "def f():\n  " + at_minimum).shape(), 0U);
    EXPECT_EQ(OneDef("f", "def f():\n  " + at_minimum.substr(1)).shape(), 0U);
    // The name does not count toward the minimum: a body of the name repeated is trivial.
    EXPECT_EQ(OneDef("f", "def f():\n  " + std::string(40, ' ') + "f f f f f f f f f f").shape(),
              0U);
    // No name, or a range past the text: nothing to pair on.
    EXPECT_EQ(OneDef("", "def ():" + std::string(body)).shape(), 0U);
    OneDef cut("weigh_all", "def weigh_all(items):" + std::string(body));
    cut.text.resize(cut.text.size() / 2);
    EXPECT_EQ(cut.shape(), 0U);
}

indexer::SymbolDelta delta(std::string name, std::string kind, std::optional<std::uint64_t> before,
                           std::optional<std::uint64_t> after, std::uint64_t shape) {
    indexer::SymbolDelta d;
    d.key = "a.py#" + name;
    d.name = std::move(name);
    d.kind = std::move(kind);
    // Each side's body hash is its own text, name included: never equal across a rename.
    if (before) {
        d.before = indexer::SymbolState{1, *before, 1, shape};
    }
    if (after) {
        d.after = indexer::SymbolState{1, *after, 1, shape};
    }
    return d;
}

TEST(EngineSymbolDiff, PairsARenameOnlyOnAUniqueShapeOfTheSameKind) {
    const std::vector<indexer::SymbolDelta> deltas{
        delta("old", "function", 1, std::nullopt, 100),     // 0 → 1: renamed
        delta("new", "function", std::nullopt, 2, 100),     // 1
        delta("twin_a", "function", 3, std::nullopt, 200),  // 2, 3: which became 4?
        delta("twin_b", "function", 4, std::nullopt, 200),  //
        delta("twin_c", "function", std::nullopt, 5, 200),  // 4
        delta("left", "function", 6, std::nullopt, 300),    // 5: 6 and 7 both claim it
        delta("right_a", "function", std::nullopt, 7, 300), // 6
        delta("right_b", "function", std::nullopt, 8, 300), // 7
        delta("Shape", "class", 9, std::nullopt, 400),      // 8: a class never pairs with
        delta("shape", "function", std::nullopt, 10, 400),  // 9: a function
        delta("tiny_a", "function", 11, std::nullopt, 0),   // 10: trivial bodies
        delta("tiny_b", "function", std::nullopt, 12, 0),   // 11
        delta("edited", "function", 13, 14, 500),           // 12: a body change is no side
    };
    const auto pairs = indexer::pair_moves(deltas);
    ASSERT_EQ(pairs.size(), 1U);
    EXPECT_EQ(pairs[0].removed, 0U);
    EXPECT_EQ(pairs[0].added, 1U);
    EXPECT_TRUE(pairs[0].renamed);
}

TEST(EngineSymbolDiff, AnExactMoveIsNotARenameAndItsShapeCountsTowardAmbiguity) {
    const std::vector<indexer::SymbolDelta> deltas{
        delta("moved", "function", 7, std::nullopt, 100),   // 0 → 1: the same text
        delta("moved", "function", std::nullopt, 7, 100),   // 1
        delta("other", "function", 8, std::nullopt, 100),   // 2: shape of 0 and 1 as well:
        delta("renamed", "function", std::nullopt, 9, 100), // 3: not certain enough to pair
    };
    const auto pairs = indexer::pair_moves(deltas);
    ASSERT_EQ(pairs.size(), 1U);
    EXPECT_EQ(pairs[0].removed, 0U);
    EXPECT_EQ(pairs[0].added, 1U);
    EXPECT_FALSE(pairs[0].renamed);
}

// Pairing is a hash join: 10k renames (20k changed definitions) pair in time
// linear in the list. A pairwise scan does 10^8 comparisons, seconds in a
// debug or sanitizer build; the join is milliseconds there.
TEST(EngineSymbolDiff, PairingTenThousandRenamesIsLinear) {
    constexpr std::size_t n = 10'000;
    std::vector<indexer::SymbolDelta> deltas;
    deltas.reserve(2 * n);
    for (std::size_t i = 0; i < n; ++i) {
        deltas.push_back(delta("old" + std::to_string(i), "function", 2 * i, std::nullopt, i + 1));
        deltas.push_back(
            delta("new" + std::to_string(i), "function", std::nullopt, 2 * i + 1, i + 1));
    }
    const std::clock_t start = std::clock(); // CPU time: load on the machine does not count
    const auto pairs = indexer::pair_moves(deltas);
    const double cpu_ms = 1000.0 * static_cast<double>(std::clock() - start) / CLOCKS_PER_SEC;
    ASSERT_EQ(pairs.size(), n);
    for (std::size_t i = 0; i < n; ++i) {
        ASSERT_EQ(pairs[i].removed, 2 * i);
        ASSERT_EQ(pairs[i].added, 2 * i + 1);
    }
    EXPECT_LT(cpu_ms, 500.0) << "pair_moves is no longer a hash join";
}

} // namespace
} // namespace ulsp::test
