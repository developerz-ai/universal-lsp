// A grammar's scanner writes its state into 1,024 bytes inside the parser, after which the parser's
// own pointers follow. The YAML, Python and Ruby scanners looked for room for less than they then
// wrote, so a file nested deep enough wrote over the first of those pointers, and the next token
// was read through it: one file took the daemon down. See cmake/Grammars.cmake.
//
// Each case walks over the length at which that happened, one parser for all of its texts. In a
// Debug build tree-sitter asserts the length, so a scanner that is too long ends the test there.
#include "support.hpp"

#include <gtest/gtest.h>
#include <tree_sitter/api.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Parser = std::unique_ptr<TSParser, decltype(&ts_parser_delete)>;
using Tree = std::unique_ptr<TSTree, decltype(&ts_tree_delete)>;

class Reader {
public:
    explicit Reader(std::string_view language) {
        EXPECT_TRUE(ts_parser_set_language(parser_.get(),
                                           ulsp::analysis::test::language(language).ts_language()));
    }

    /// Whether `text` was read without a syntax error.
    [[nodiscard]] bool reads(std::string_view text) const {
        const Tree tree{ts_parser_parse_string(parser_.get(), nullptr, text.data(),
                                               static_cast<std::uint32_t>(text.size())),
                        ts_tree_delete};
        return tree != nullptr && !ts_node_has_error(ts_tree_root_node(tree.get()));
    }

private:
    Parser parser_{ts_parser_new(), ts_parser_delete};
};

/// `line` once at each of `depth` levels, each a column further in.
std::string nested(std::size_t depth, std::string_view line) {
    std::string out;
    for (std::size_t i = 0; i < depth; ++i) {
        out.append(i, ' ').append(line).append("\n");
    }
    return out;
}

/// A call that opens a heredoc for each of `words`, and their bodies.
std::string heredocs(const std::vector<std::string>& words) {
    std::string opened;
    std::string bodies;
    for (const auto& word : words) {
        opened += (opened.empty() ? "<<" : ", <<") + word;
        bodies += "text\n" + word + "\n";
    }
    return "def before\n  call(" + opened + ")\n" + bodies + "end\n";
}

TEST(ScannerState, DeepYamlStaysInItsRoom) {
    const Reader yaml("yaml");
    for (std::size_t depth = 240; depth <= 270; ++depth) { // 10 bytes, and 4 a level
        (void)yaml.reads(nested(depth, "a:"));
    }
    EXPECT_TRUE(yaml.reads("a:\n  b: 1\n"));
}

TEST(ScannerState, APythonStringUnderDeepBlocksStaysInItsRoom) {
    const Reader python("python");
    for (std::size_t depth = 495; depth <= 520; ++depth) { // 2 bytes, one a string, 2 a level
        (void)python.reads(nested(depth, "if a:") + std::string(depth, ' ') + "x = f\"{a}\"\n");
    }
    EXPECT_TRUE(python.reads("if a:\n    x = f\"{a}\"\n"));
}

TEST(ScannerState, RubyHeredocsOnOneLineStayInTheirRoom) {
    const Reader ruby("ruby");
    for (std::size_t words = 990; words <= 1010; ++words) { // 2 bytes, and 4 and its word for each
        std::vector<std::string> each;
        for (std::size_t i = 0; i < 5; ++i) {
            each.emplace_back(words / 5 + (i < words % 5 ? 1 : 0), static_cast<char>('A' + i));
        }
        (void)ruby.reads(heredocs(each));
    }
    EXPECT_TRUE(ruby.reads(heredocs({"ONE", "TWO"})));
}

// Its length was written in one byte, and what follows it was then read from the wrong place on.
TEST(ScannerState, ALongRubyHeredocWordIsNotReadBackAsAShortOne) {
    const Reader ruby("ruby");
    EXPECT_TRUE(ruby.reads(heredocs({std::string(255, 'A')})));
    for (const std::size_t length : {256U, 257U, 300U, 512U, 900U}) {
        (void)ruby.reads(heredocs({std::string(length, 'A'), "B", "C", "D"}));
    }
    EXPECT_TRUE(ruby.reads(heredocs({"ONE", "TWO"})));
}

} // namespace
