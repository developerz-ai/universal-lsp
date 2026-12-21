// A long run of siblings — thousands of comment lines, at the top of a file or
// in a class body — costs extraction work in proportion to its length, not its
// square. Work, not time (a sanitizer build's clock says nothing), counted two
// ways at N and at 4N lines:
//
// - child steps: ts_node_child / ts_node_named_child / ts_node_field_name_for_child
//   walk from the first child to index i, i + 1 steps each call (this suite is
//   linked with --wrap, so every call from analysis is counted). A loop over i
//   is quadratic; parse::children steps with a cursor.
// - the widest match tree-sitter itself holds: every node it enters copies and
//   compares the capture lists of the matches in progress, so a match that
//   captures the whole run (`(comment)* @doc . (function ...)` as written)
//   costs the run's length at each of its nodes. Lifted (parse/leading_runs.hpp),
//   no match tree-sitter holds grows with the run.
//
// And one declaration of many names (`var a = f(), b = g(), ...`): the
// ts_node_start_byte reads that find each reference's owning name.
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the wrappers below count into
// it
std::uint64_t g_child_steps = 0;
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): counted into below
std::uint64_t g_start_reads = 0;

} // namespace

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp):
// the linker's names
extern "C" {
TSNode __real_ts_node_child(TSNode node, std::uint32_t index);
TSNode __real_ts_node_named_child(TSNode node, std::uint32_t index);
const char* __real_ts_node_field_name_for_child(TSNode node, std::uint32_t index);
std::uint32_t __real_ts_node_start_byte(TSNode node);

std::uint32_t __wrap_ts_node_start_byte(TSNode node) {
    ++g_start_reads;
    return __real_ts_node_start_byte(node);
}

TSNode __wrap_ts_node_child(TSNode node, std::uint32_t index) {
    g_child_steps += std::uint64_t{index} + 1;
    return __real_ts_node_child(node, index);
}

TSNode __wrap_ts_node_named_child(TSNode node, std::uint32_t index) {
    g_child_steps += std::uint64_t{index} + 1;
    return __real_ts_node_named_child(node, index);
}

const char* __wrap_ts_node_field_name_for_child(TSNode node, std::uint32_t index) {
    g_child_steps += std::uint64_t{index} + 1;
    return __real_ts_node_field_name_for_child(node, index);
}
}

// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)

namespace {

using namespace ulsp::analysis;

struct Shape {
    std::string_view language;
    std::string_view where;   // what the run is in
    std::string_view head;    // the file up to the run
    std::string_view comment; // one line of the run
    std::string_view tail;    // the file after it: a definition the run documents
};

// Every language with a doc-comment pattern, every language that reads a
// body's children itself, and the rest of the commonly used ones.
const std::vector<Shape>& shapes() {
    static const std::vector<Shape> all{
        {"typescript", "the file", "", "// c\n", "function f() {}\n"},
        {"typescript", "a body", "class C {\n", "// c\n", "m() {}\n}\n"},
        {"javascript", "the file", "", "/* c */\n", "function f() {}\n"},
        {"javascript", "a body", "class C {\n", "// c\n", "m() {}\n}\n"},
        {"tsx", "the file", "", "/** c */\n", "export function f() {}\n"},
        {"tsx", "a body", "class C {\n", "// c\n", "m() {}\n}\n"},
        {"ruby", "the file", "", "# c\n", "def f; end\n"},
        {"ruby", "a body", "class C\n", "# c\n", "def m; end\nend\n"},
        {"go", "the file", "package p\n", "// c\n", "func F() {}\n"},
        {"go", "a body", "package p\ntype T struct {\n", "// c\n", "a int\n}\n"},
        {"c", "the file", "", "// c\n", "int f(void) { return 0; }\n"},
        {"c", "a body", "struct S {\n", "/* c */\n", "int m;\n};\n"},
        {"cpp", "the file", "", "// c\n", "int f() { return 0; }\n"},
        {"cpp", "a body", "class C {\n", "// c\n", "void m();\n};\n"},
        {"rust", "the file", "", "// c\n", "fn f() {}\n"},
        {"rust", "a body", "impl C {\n", "/// c\n", "fn m() {}\n}\n"},
        {"java", "the file", "", "// c\n", "class A {}\n"},
        {"java", "a body", "class A {\n", "// c\n", "void m() {}\n}\n"},
        {"python", "the file", "", "# c\n", "def f(): pass\n"},
    };
    return all;
}

std::string source(const Shape& shape, int lines) {
    std::string out(shape.head);
    for (int i = 0; i < lines; ++i) {
        out += shape.comment;
    }
    out += shape.tail;
    return out;
}

struct Work {
    std::uint64_t child_steps = 0;
    std::uint32_t widest_match = 0;
};

Work work(const Shape& shape, int lines) {
    const auto text = source(shape, lines);
    const auto& language = test::language(shape.language);
    g_child_steps = 0;
    const auto facts = test::extract(shape.language, text);
    EXPECT_FALSE(facts.partial) << shape.language << " at " << lines << " lines";
    Work out{.child_steps = g_child_steps, .widest_match = 0};

    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const parse::QueryCursorHandle cursor(ts_query_cursor_new());
    ts_query_cursor_exec(cursor.get(), language.queries().extraction().get(),
                         ts_tree_root_node(tree.get()));
    TSQueryMatch match{};
    while (ts_query_cursor_next_match(cursor.get(), &match)) {
        out.widest_match = std::max<std::uint32_t>(out.widest_match, match.capture_count);
    }
    return out;
}

TEST(SiblingRunsWork, GrowsWithTheRunNotItsSquare) {
    constexpr int kLines = 250;
    for (const auto& shape : shapes()) {
        const auto what = std::string(shape.language) + " in " + std::string(shape.where);
        const auto small = work(shape, kLines);
        const auto large = work(shape, 4 * kLines);
        // Linear: four times the lines, four times the steps, and some to spare.
        EXPECT_LE(large.child_steps, 5 * small.child_steps + 100)
            << what << ": " << small.child_steps << " child steps at " << kLines << " lines, "
            << large.child_steps << " at " << 4 * kLines;
        EXPECT_EQ(large.widest_match, small.widest_match)
            << what << ": tree-sitter holds a match of " << large.widest_match << " captures at "
            << 4 * kLines << " lines";
    }
}

// `var a0 = make(), a1 = make(), ...`: one node declaring every name. Which
// name owns each initializer is a search, not a scan of the names before it.
TEST(SiblingRunsWork, NamesOfOneDeclarationCostTheirNumberNotItsSquare) {
    const auto reads = [](int names) {
        std::string text = "struct S {\n  var a0 = make()";
        for (int i = 1; i < names; ++i) {
            text += ",\n    a" + std::to_string(i) + " = make()"; // a long line reads as minified
        }
        text += "\n}\n";
        g_start_reads = 0;
        const auto facts = test::extract("swift", text);
        EXPECT_FALSE(facts.partial) << names << " names";
        EXPECT_EQ(facts.defs.size(), static_cast<std::size_t>(names) + 1) << "S and its names";
        return g_start_reads;
    };
    constexpr int kNames = 250;
    const auto small = reads(kNames);
    const auto large = reads(4 * kNames);
    EXPECT_LE(large, 5 * small + 100)
        << small << " start reads at " << kNames << " names, " << large << " at " << 4 * kNames;
}

// What the lift keeps: the definition after the run is documented by all of it.
TEST(SiblingRunsWork, TheWholeRunIsTheDoc) {
    for (const std::string_view language : {"typescript", "javascript", "tsx", "ruby", "go"}) {
        const auto& shape = *std::ranges::find(shapes(), language, &Shape::language);
        const auto text = source(shape, 1000);
        const auto facts = test::extract(language, text);
        ASSERT_EQ(facts.defs.size(), 1U) << language;
        EXPECT_EQ(facts.defs.doc[0].begin, shape.head.size()) << language;
        EXPECT_EQ(facts.defs.doc[0].end, text.size() - shape.tail.size() - 1) << language;
    }
}

} // namespace
