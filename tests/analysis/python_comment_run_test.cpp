// The Python scanner patch (cmake/patches/python-comment-run.cmake) stops its
// INDENT / DEDENT lookahead at a comment line once the rest of the run cannot
// change the answer. Two things pin it:
//
// - Same trees. python/comment_runs/trees.txt holds the S-expression and the
//   node byte ranges of every listed file as the UNPATCHED scanner
//   (tree-sitter-python v0.25.0) parsed it: the repo's Python fixtures, and
//   python/comment_runs/*.py — comment runs at, above and below their block, at EOF, before
//   except/else, in brackets and strings, after a syntax error, plus random comment/indent mixes.
//   comment_runs/service.py is polyglot/pkg/service.py as it was parsed: that one may change.
//   Never regenerate it from a patched build: it is the reference.
// - Linear work. Each parse reads its input through a callback that hands out
//   one byte per call, so the call count is every character the lexer and the
//   scanner looked at, lookahead included. A comment run of 4N lines must cost
//   about 4x a run of N, not 16x.
#include "engine/core/error.hpp"
#include "support.hpp"

#include <gtest/gtest.h>
#include <tree_sitter/api.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using ulsp::analysis::test::read_file;

using Parser = std::unique_ptr<TSParser, decltype(&ts_parser_delete)>;
using Tree = std::unique_ptr<TSTree, decltype(&ts_tree_delete)>;

Parser python_parser() {
    Parser parser{ts_parser_new(), ts_parser_delete};
    if (!ts_parser_set_language(parser.get(),
                                ulsp::analysis::test::language("python").ts_language())) {
        throw ulsp::core::InvariantError("python_comment_run_test", "python grammar rejected",
                                         "check the runtime's ABI range");
    }
    return parser;
}

/// The S-expression, then on a line of its own `start-end` byte ranges of
/// every node a tree cursor visits, in document order: the S-expression has
/// none, and a node's range could move while its shape stays.
std::string sexp(TSParser* parser, std::string_view text) {
    const Tree tree{ts_parser_parse_string(parser, nullptr, text.data(),
                                           static_cast<std::uint32_t>(text.size())),
                    ts_tree_delete};
    const TSNode root = ts_tree_root_node(tree.get());
    const std::unique_ptr<char, decltype(&free)> s{ts_node_string(root), free};
    std::string out = s.get();
    out += '\n';
    TSTreeCursor cursor = ts_tree_cursor_new(root);
    for (bool more = true, first = true; more; first = false) {
        const TSNode node = ts_tree_cursor_current_node(&cursor);
        out += first ? "" : " ";
        out += std::to_string(ts_node_start_byte(node));
        out += '-';
        out += std::to_string(ts_node_end_byte(node));
        if (ts_tree_cursor_goto_first_child(&cursor)) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(&cursor)) {
            if (!ts_tree_cursor_goto_parent(&cursor)) {
                more = false;
                break;
            }
        }
    }
    ts_tree_cursor_delete(&cursor);
    return out;
}

/// "== <path>\n<s-expression>\n<ranges>\n" entries, path relative to
/// ULSP_ANALYSIS_FIXTURES.
std::map<std::string, std::string> golden_trees() {
    std::map<std::string, std::string> out;
    std::istringstream in(read_file(ULSP_ANALYSIS_FIXTURES "/python/comment_runs/trees.txt"));
    std::string header;
    std::string tree;
    std::string ranges;
    while (std::getline(in, header) && std::getline(in, tree) && std::getline(in, ranges)) {
        if (!header.starts_with("== ")) {
            throw ulsp::core::InvariantError("python_comment_run_test",
                                             "trees.txt: expected '== <path>', got: " + header,
                                             "fix the golden's entry");
        }
        out.emplace(header.substr(3), tree.append("\n").append(ranges));
    }
    return out;
}

TEST(PythonCommentRun, TreesMatchTheUnpatchedScanner) {
    const auto golden = golden_trees();
    const fs::path root{ULSP_ANALYSIS_FIXTURES};
    for (const auto& entry : fs::directory_iterator(root / "python" / "comment_runs")) {
        if (entry.path().extension() == ".py") {
            const auto rel = fs::path("python") / "comment_runs" / entry.path().filename();
            EXPECT_TRUE(golden.contains(rel.generic_string()))
                << rel << " has no tree in trees.txt: add one parsed by the unpatched scanner";
        }
    }
    const Parser parser = python_parser();
    for (const auto& [rel, expected] : golden) {
        SCOPED_TRACE(rel);
        const fs::path file = root / rel;
        ASSERT_TRUE(fs::exists(file)) << file << " is gone: remove its entry from trees.txt";
        EXPECT_EQ(sexp(parser.get(), read_file(file.string())), expected);
    }
}

struct Source {
    std::string_view text;
    std::uint64_t reads = 0;
};

const char* read_one_byte(void* payload, std::uint32_t byte, TSPoint /*point*/,
                          std::uint32_t* bytes_read) {
    auto* source = static_cast<Source*>(payload);
    ++source->reads;
    if (byte >= source->text.size()) {
        *bytes_read = 0;
        return "";
    }
    *bytes_read = 1;
    return source->text.data() + byte;
}

/// Characters the parse looked at, lookahead and re-reads included.
std::uint64_t reads(TSParser* parser, std::string_view text) {
    Source source{.text = text};
    const TSInput input{.payload = &source,
                        .read = read_one_byte,
                        .encoding = TSInputEncodingUTF8,
                        .decode = nullptr};
    const Tree tree{ts_parser_parse(parser, nullptr, input), ts_tree_delete};
    EXPECT_FALSE(ts_node_has_error(ts_tree_root_node(tree.get()))) << text.substr(0, 200);
    return source.reads;
}

std::string run(std::string_view indent, int lines) {
    std::string out;
    for (int i = 0; i < lines; ++i) {
        out += std::string(indent) + "# comment line " + std::to_string(i) + "\n";
    }
    return out;
}

constexpr int kLines = 250;

/// reads(4N lines) / reads(N lines): about 4 when linear, about 16 when quadratic.
double growth(const std::string& head, std::string_view indent, const std::string& tail) {
    const Parser parser = python_parser();
    const auto small = reads(parser.get(), head + run(indent, kLines) + tail);
    const auto large = reads(parser.get(), head + run(indent, 4 * kLines) + tail);
    return static_cast<double>(large) / static_cast<double>(small);
}

TEST(PythonCommentRun, ARunCostsItsLength) {
    EXPECT_LT(growth("x = 1\n", "", "y = 2\n"), 5.0) << "top level";
    EXPECT_LT(growth("class A:\n    x = 1\n", "    ", "    y = 2\n"), 5.0) << "class body";
    EXPECT_LT(growth("class A:\n", "    ", "    y = 2\n"), 5.0) << "class body, run first";
    EXPECT_LT(growth("class A:\n    def f(self):\n        x = 1\n", "        ", "y = 2\n"), 5.0)
        << "method body, run before the dedent";
    EXPECT_LT(growth("class A:\n    def f(self):\n        x = 1\n", "", "y = 2\n"), 5.0)
        << "shallow run that ends the blocks";
}

// Known quadratic, pinned: a run shallower than its block that the block then
// resumes (commented-out code at column 0 inside a method). Whether to DEDENT
// at each of its lines depends on the line after the run, and the scanner
// keeps no position to remember it by. If this starts passing a lower bound,
// the scanner got better: move the case into ARunCostsItsLength.
TEST(PythonCommentRun, AShallowRunTheBlockResumesIsStillQuadratic) {
    EXPECT_GT(growth("class A:\n    def f(self):\n        x = 1\n", "", "        return x\n"),
              12.0);
}

} // namespace
