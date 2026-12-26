// A long run of siblings — thousands of comment lines, at the top of a file or
// in a class body — costs extraction work in proportion to its length, not its
// square. Work, not time (a sanitizer build's clock says nothing), counted two
// ways at N and at 4N lines:
//
// - child steps: ts_node_child / ts_node_named_child / ts_node_field_name_for_child
//   walk from the first child to index i, i + 1 steps each call (tree_reads.hpp:
//   every call from analysis is counted). A loop over i is quadratic;
//   parse::children steps with a cursor.
// - the widest match tree-sitter itself holds: every node it enters copies and
//   compares the capture lists of the matches in progress, so a match that
//   captures the whole run (`(comment)* @doc . (function ...)` as written)
//   costs the run's length at each of its nodes. Lifted (parse/leading_runs.hpp),
//   no match tree-sitter holds grows with the run.
//
// - every other step (walk_steps): a step to the sibling before or after a node scans
//   the parent's children, so a walk from sibling to sibling is quadratic too.
//
// And one declaration of many names (`var a = f(), b = g(), ...`): the
// ts_node_start_byte reads that find each reference's owning name.
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "support.hpp"
#include "tree_reads.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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
    test::reset_tree_reads();
    const auto facts = test::extract(shape.language, text);
    EXPECT_FALSE(facts.partial) << shape.language << " at " << lines << " lines";
    Work out{.child_steps = test::tree_reads().index_steps, .widest_match = 0};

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

// Without this every bound below holds of 0 steps.
TEST(TreeReads, OfAnExtractionAreCounted) {
    test::reset_tree_reads();
    test::extract("c", "// d\nint f(void) { return 0; }\n");
    EXPECT_GT(test::tree_reads().steps(), 0U);
    EXPECT_GT(test::tree_reads().start_reads, 0U);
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
        test::reset_tree_reads();
        const auto facts = test::extract("swift", text);
        EXPECT_FALSE(facts.partial) << names << " names";
        EXPECT_EQ(facts.defs.size(), static_cast<std::size_t>(names) + 1) << "S and its names";
        return test::tree_reads().start_reads;
    };
    constexpr int kNames = 250;
    const auto small = reads(kNames);
    const auto large = reads(4 * kNames);
    EXPECT_LE(large, 5 * small + 100)
        << small << " start reads at " << kNames << " names, " << large << " at " << 4 * kNames;
}

/// `count` times `each`, with `%` its number, between `head` and `tail`.
struct Repeated {
    std::string_view language;
    std::string_view what;
    std::string_view head;
    std::string_view each;
    std::string_view tail;
};

std::string source(const Repeated& shape, int count) {
    std::string out(shape.head);
    for (int i = 0; i < count; ++i) {
        for (const char c : shape.each) {
            out += c == '%' ? std::to_string(i) : std::string(1, c);
        }
    }
    out += shape.tail;
    return out;
}

/// Items side by side.
const std::vector<Repeated>& repeated() {
    static const std::vector<Repeated> all{
        {"rust", "comments above a module", "", "// c\n", "mod m;\n"},
        {"rust", "comments above a macro", "", "// c\n", "macro_rules! m { () => {} }\n"},
        {"rust", "comments above an import", "", "// c\n", "use a::b;\n"},
        {"rust", "comments in an implementation", "impl C {\n", "// c\n", "fn m() {}\n}\n"},
        {"rust", "documented functions", "", "/// d\nfn f_%() {}\n", ""},
        {"rust", "attributes on functions", "", "#[inline]\nfn f_%() {}\n", ""},
        {"rust", "attributes with a text", "", "#[a(\"x\")]\n", "fn f() {}\n"},
        {"rust", "attributes with a path", "", "#[a::b]\n", "fn f() {}\n"},
        {"rust", "modules", "", "mod m_%;\n", ""},
        {"rust", "imports", "", "use a::b_%;\n", ""},
        {"rust", "items given to a macro", "m! {\n", "#[a]\nfn f_%() {}\n", "}\n"},
        {"rust", "macros given an item", "", "m! { fn f_%() {} }\n", ""},
        {"rust", "attributes of a macro given an item", "", "#[a]\n", "m! { fn f() {} }\n"},
        {"rust", "lists of items a macro writes", "macro_rules! m { ($($i:item)*) => {\n",
         "$( #[a] $i )*\n", "} }\n"},
        {"php", "functions of a namespace", "<?php\nnamespace A;\n", "function f_%() {}\n", ""},
        {"php", "namespaces", "<?php\n", "namespace A_%;\nfunction f() {}\n", ""},
        {"php", "imported functions", "<?php\n", "use function A\\f_%;\n", "define('X', 1);\n"},
        {"php", "constants", "<?php\n", "define('X_%', 1);\n", ""},
        {"php", "pieces of a test's name", "<?php\nit('", "a\\'", "', function () {});\n"},
        {"javascript", "exported names", "export {\n", "a_%,\n", "};\n"},
        {"typescript", "exported names", "export {\n", "a_%,\n", "};\n"},
        {"typescript", "names exported again", "export {\n", "a_%,\n", "} from './x';\n"},
        {"javascript", "constants taken from an object", "const {\n", "a_%,\n", "} = o;\n"},
        {"typescript", "constants taken from an object", "const {\n", "a_%,\n", "} = o;\n"},
        {"tsx", "constants taken from an object", "const {\n", "a_%,\n", "} = o;\n"},
        {"typescript", "exported constants", "export const {\n", "a_%: b_%,\n", "} = o;\n"},
        {"typescript", "variables taken from a list", "let [\n", "a_%,\n", "] = o;\n"},
        {"typescript", "names of a require", "const {\n", "a_%,\n", "} = require('./x');\n"},
        {"typescript", "locals taken from an object", "function f() {\nconst {\n", "a_%,\n",
         "} = o;\n}\n"},
        {"typescript", "names in a parameter", "function f({\n", "a_%,\n", "}: P) {}\n"},
        {"javascript", "names in a parameter", "function f({\n", "a_%,\n", "}) {}\n"},
        {"typescript", "parameters", "function f(\n", "a_%: A,\n", ") {}\n"},
        {"javascript", "parameters", "const f = (\n", "a_%,\n", ") => 1;\n"},
        {"typescript", "imported names", "import {\n", "a_%,\n", "} from './x';\n"},
        {"typescript", "names imported as others", "import {\n", "a_% as b_%,\n",
         "} from './x';\n"},
        {"javascript", "variables before a route", "", "const r_% = f();\n", "r_1.get('/a', h);\n"},
        {"typescript", "variables before a route", "", "const r_% = f();\n", "r_1.get('/a', h);\n"},
        {"javascript", "pieces of a route's path", "app.get('/", "a\\n", "', h);\n"},
        {"ruby", "pieces of a route's path", "get \"/", "a\\n", "\" do\nend\n"},
        {"haskell", "signatures", "module A where\n", "f_% :: Int\nf_% = 1\n", ""},
        {"dart", "members of a chain", "void f() {\n  a", ".b_%", ";\n}\n"},
        {"csharp", "classes of a namespace", "namespace A;\n", "class C_% { }\n", ""},
        {"ruby", "modules of one include", "class A\n include M", ", M_%", "\nend\n"},
        {"ruby", "comments in an include", "class A\n include M,\n", "# c\n", "N\nend\n"},
    };
    return all;
}

// What stands before an item, or after it, is read once for all its siblings: neither
// a run above one item nor many items side by side costs its square.
TEST(SiblingRunsWork, ALookBesideAnItemCostsNoScanOfItsSiblings) {
    auto shapes = repeated();
    shapes.push_back({"swift", "calls on an implicit member", "let x: A = .a", ".b()\n", ""});
    constexpr int kCount = 250;
    for (const auto& shape : shapes) {
        const auto steps = [&](int count) {
            const auto text = source(shape, count);
            test::reset_tree_reads();
            const auto facts = test::extract(shape.language, text);
            EXPECT_FALSE(facts.partial) << shape.language << ": " << shape.what;
            return test::tree_reads().steps();
        };
        const auto few = steps(kCount);
        const auto many = steps(4 * kCount);
        EXPECT_LE(many, 5 * few + 100)
            << shape.language << ", " << shape.what << ": " << few << " steps at " << kCount << ", "
            << many << " at " << 4 * kCount;
    }
}

// tree-sitter compares each match it has not finished with all the others at every node: one
// left open at each of many siblings — `(a)? @x (b)`, at every `a` — is a cube. Past the limit
// a cursor reports it, whatever the machine.
TEST(SiblingRunsWork, NoRunLeavesAMatchUnfinishedAtEachOfIt) {
    constexpr int kCount = 400;
    for (const auto& shape : repeated()) {
        const auto text = source(shape, kCount);
        const auto& language = test::language(shape.language);
        const auto tree = parse::parse({.language = language.ts_language(),
                                        .bytes = text,
                                        .old_tree = nullptr,
                                        .included_ranges = {}},
                                       {})
                              .value();
        const auto queries = language.queries();
        const auto highlights = language.highlights();
        for (const auto* query :
             {&queries.extraction(), queries.rooted(), queries.scope_query(), highlights.get(),
              queries.has_routes() ? &queries.routes() : nullptr}) {
            if (query == nullptr) {
                continue;
            }
            const parse::QueryCursorHandle cursor(ts_query_cursor_new());
            ts_query_cursor_set_match_limit(cursor.get(), kCount / 2);
            ts_query_cursor_exec(cursor.get(), query->get(), ts_tree_root_node(tree.get()));
            TSQueryMatch match{};
            while (ts_query_cursor_next_match(cursor.get(), &match)) {
            }
            EXPECT_FALSE(ts_query_cursor_did_exceed_match_limit(cursor.get()))
                << query->what() << ": " << shape.what;
        }
    }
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
