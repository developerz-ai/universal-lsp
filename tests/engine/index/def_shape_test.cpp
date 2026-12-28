// Rename pairing (issue #362): a definition's shape leaves its own name out,
// so `pair_moves` reports a renamed definition as one change. What it pairs is
// a report an agent acts on: never a guess between two candidates, never a
// trivial body, never a rename that also edited the text.
#include "../perf/counted_alloc.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/def_shape.hpp"
#include "engine/index/file_record.hpp"
#include "engine/index/symbol_diff.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::indexer {
// Internal diagnostic seam: logical byte work and peak normalization scratch.
using analysis::extract::FileFacts;
using ShapeWork = std::pair<std::size_t, std::size_t>;
ShapeWork def_shape_work(const FileFacts& facts, std::uint32_t def, std::string_view text);
using DigestWork = std::array<std::size_t, 3>;
std::vector<DefDigest> file_digests(const FileFacts&, std::string_view, DigestWork*);
} // namespace ulsp::indexer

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

TEST(EngineDefShape, StreamMatchesTheContiguousFingerprintAcrossSegmentBoundaries) {
    for (const std::size_t padding : {0U, 32U, 239U, 240U, 241U, 1024U, 4096U}) {
        const std::string before = "auto Store.";
        const std::string between = "(int m_value) {";
        const std::string kept = std::string(padding, ' ') + "client.self.m(); m_value += 42; ";
        const std::string ending = "(m_value); /* enough bytes to pair */ }";
        const OneDef fixture("m", before + "m" + between + kept + "this->m" + ending);
        const auto expected =
            core::hash64(before + marker + between + kept + "this->" + marker + ending);
        EXPECT_EQ(fixture.shape(), expected == 0 ? 1 : expected) << padding;
    }
    // Literal marker bytes do not count toward the minimum either.
    const std::string short_body(indexer::min_shape_bytes - 1, 'x');
    EXPECT_EQ(OneDef("m", "def m(): " + short_body + marker).shape(), 0U);
}

/// Generated JS definition spans, without involving the parser or its budgets.
struct ShapeFile {
    FileFacts facts;
    std::string text;

    ShapeFile(std::uint32_t definitions, bool nested) {
        for (std::uint32_t d = 0; d < definitions; ++d) {
            const std::string name = "fn" + std::to_string(1000 + d);
            const auto begin = size();
            text += "function ";
            const auto at = size();
            text += name;
            const auto name_end = size();
            text += "() {";
            facts.defs.kind.push_back(analysis::extract::DefKind::function);
            facts.defs.name.push_back(
                {static_cast<std::uint32_t>(facts.strings.size()), name_end - at});
            facts.strings += name;
            facts.defs.name_range.push_back({{at, name_end}, 0, 0, 0, 0});
            facts.defs.signature.push_back({begin, size()});
            text += "\n  consume(first_argument, second_argument);\n  " + name + "();\n";
            if (!nested) {
                text += "}\n";
            }
            facts.defs.range.push_back({{begin, size()}, 0, 0, 0, 0});
        }
        if (nested) {
            for (auto it = facts.defs.range.rbegin(); it != facts.defs.range.rend(); ++it) {
                text += "}\n";
                it->bytes.end = size();
            }
        }
    }

    std::uint32_t size() const { return static_cast<std::uint32_t>(text.size()); }
};

TEST(EngineDefShape, FlatAndNestedSpansHaveBoundedWorkPerSourceByte) {
    for (const bool nested : {false, true}) {
        for (const std::uint32_t size : {16U, 64U, 256U, 1024U}) {
            SCOPED_TRACE(testing::Message() << "nested=" << nested << ", definitions=" << size);
            ShapeFile source(size, nested);
            if (nested) {
                // Charge overlapping signatures too, independently of the shape budget.
                for (std::uint32_t d = 0; d < size; ++d) {
                    source.facts.defs.signature[d].end = source.facts.defs.range[d].bytes.end - 48;
                }
            }
            std::array<std::size_t, 3> work{};
            const auto digests = indexer::file_digests(source.facts, source.text, &work);
            ASSERT_EQ(digests.size(), size);
            for (const auto bytes : work) {
                EXPECT_GT(bytes, 0U);
                EXPECT_LE(bytes, 8U * source.text.size());
            }
            EXPECT_EQ(digests.front().shape == std::numeric_limits<std::uint64_t>::max(), nested);
            EXPECT_NE(digests.back().shape, std::numeric_limits<std::uint64_t>::max());
        }
    }
}

TEST(EngineDefShape, NormalizationNeedsNoHeapAndHasFixedScratch) {
    const ShapeFile source(32, true);
    for (std::uint32_t d = 0; d < source.facts.defs.size(); ++d) {
        const auto [work, scratch] = indexer::def_shape_work(source.facts, d, source.text);
        std::uint64_t shape = 0;
        const auto allocations = perf::count_allocations(
            [&] { shape = indexer::def_shape(source.facts, d, source.text); });
        EXPECT_NE(shape, 0U);
        EXPECT_GT(work, 0U);
        EXPECT_EQ(allocations.bytes, 0U);
        EXPECT_LE(scratch, 1024U);
    }
}

TEST(EngineDefShape, CompleteRangesAgreeAcrossOffsetsAndDigestWorkPaths) {
    const OneDef small("m", "def m(): return some_complete_expression()\n");
    const auto small_digest = indexer::file_digests(small.facts, small.text, nullptr).front();
    EXPECT_EQ(small_digest.body, core::hash64(small.text));
    EXPECT_EQ(small_digest.signature, core::hash64("def m():"));
    EXPECT_EQ(small_digest.shape, small.shape());

    ShapeFile nested(64, true);
    nested.facts.defs.signature[1].end = nested.facts.defs.range[1].bytes.end - 48;
    const auto shared = indexer::file_digests(nested.facts, nested.text, nullptr);
    // Row 0 consumes the direct budget. Row 1 starts unaligned and uses the shared table.
    const auto span = nested.facts.defs.range[1].bytes;
    const auto declaration = nested.facts.defs.name_range[1].bytes;
    const auto signature_end = nested.facts.defs.signature[1].end;
    const auto single = [&](std::string text, std::uint32_t offset, std::uint32_t split) {
        OneDef shifted("fn1001", std::string(offset, ' ') + std::move(text));
        shifted.facts.defs.range.front().bytes.begin = offset;
        shifted.facts.defs.signature.front() = {offset, offset + split};
        const auto shift = [=](std::uint32_t at) { return offset + at - span.begin; };
        const analysis::extract::Span name{shift(declaration.begin), shift(declaration.end)};
        shifted.facts.defs.name_range.front().bytes = name;
        return indexer::file_digests(shifted.facts, shifted.text, nullptr).front();
    };
    const auto original = nested.text.substr(span.begin, span.end - span.begin);
    const auto moved = single(original, 17, signature_end - span.begin);
    EXPECT_EQ(shared[1].body, moved.body);
    EXPECT_EQ(shared[1].signature, moved.signature);

    const auto last = nested.facts.defs.range.back().bytes;
    auto changed = nested.text;
    changed[last.end - 6] = 'X';
    const auto edited = indexer::file_digests(nested.facts, changed, nullptr);
    EXPECT_NE(shared.front().body, edited.front().body);
    EXPECT_NE(shared[1].body, edited[1].body);
    EXPECT_NE(shared.back().body, edited.back().body);
    EXPECT_EQ(shared.front().signature, edited.front().signature);
    EXPECT_EQ(shared.back().signature, edited.back().signature);
    changed[signature_end - 1] = 'X';
    const auto signed_edit = indexer::file_digests(nested.facts, changed, nullptr);
    EXPECT_NE(shared[1].signature, signed_edit[1].signature);
}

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

TEST(EngineDefShape, LongNamesDeclineOnlyRenameInference) {
    const std::string name(129, 'x');
    const OneDef source(name, "def " + name + "():" + std::string(body));
    ASSERT_NE(source.shape(), 0U);
    const auto first = indexer::file_digests(source.facts, source.text, nullptr).front();
    EXPECT_EQ(first.shape, std::numeric_limits<std::uint64_t>::max());
    auto changed = source.text;
    changed.back() = ' ';
    const auto last = indexer::file_digests(source.facts, changed, nullptr).front();
    EXPECT_EQ(last.shape, first.shape);
    EXPECT_EQ(last.signature, first.signature);
    EXPECT_NE(last.body, first.body);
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

TEST(EngineSymbolDiff, UnreadShapesCannotPairOrMakeOtherRenamesLookUnique) {
    constexpr auto unread = std::numeric_limits<std::uint64_t>::max();
    const std::vector<indexer::SymbolDelta> deltas{
        delta("unknown_old", "function", 1, std::nullopt, unread),
        delta("unknown_new", "function", std::nullopt, 2, unread),
        delta("old", "function", 3, std::nullopt, 10),
        delta("new", "function", std::nullopt, 4, 10),
        delta("move", "function", 5, std::nullopt, unread),
        delta("move", "function", std::nullopt, 5, unread),
        delta("old_type", "class", 6, std::nullopt, 20),
        delta("new_type", "class", std::nullopt, 7, 20),
    };
    const auto pairs = indexer::pair_moves(deltas);
    ASSERT_EQ(pairs.size(), 2U);
    EXPECT_EQ(pairs[0].removed, 4U);
    EXPECT_EQ(pairs[0].added, 5U);
    EXPECT_FALSE(pairs[0].renamed);
    EXPECT_EQ(pairs[1].removed, 6U);
    EXPECT_EQ(pairs[1].added, 7U);
    EXPECT_TRUE(pairs[1].renamed);
}

} // namespace
} // namespace ulsp::test
