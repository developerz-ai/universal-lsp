// A comment in a comment, a template string in a template string: as deep as the file is long.
// The scanners of four grammars called themselves for each, and 120 KB of `(*` ended the published
// Linux binary, whose threads have 1 MiB of stack. See cmake/patches/nested-text.cmake.
#include "small_stack.hpp"
#include "support.hpp"

#include <gtest/gtest.h>
#include <tree_sitter/api.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

struct Nested {
    std::string_view language;
    std::string_view before;
    std::string_view open;
    std::string_view close;
    std::string_view after;
};

constexpr std::array nested_texts{
    Nested{"ocaml", "", "(* ", "*) ", "let foo = 1\n"},
    Nested{"elm", "", "{- ", "-} ", "\nfoo = 1\n"},
    Nested{"haskell", "", "{- ", "-} ", "\nfoo = 1\n"},
    Nested{"julia", "", "#= ", "=# ", "\nfoo() = 1\n"},
    Nested{"rust", "", "/* ", "*/ ", "\nfn foo() {}\n"},
    Nested{"swift", "", "/* ", "*/ ", "\nfunc foo() {}\n"},
    Nested{"kotlin", "", "/* ", "*/ ", "\nfun foo() {}\n"},
    Nested{"scala", "", "/* ", "*/ ", "\nobject Foo\n"},
    Nested{"dart", "", "/* ", "*/ ", "\nvoid foo() {}\n"},
    Nested{"svelte", "{#if ", "`${ ", "}` ", "}a{/if}\n"},
    Nested{"astro", "<div>{", "`${ ", "}` ", "}</div>\n"},
};

/// Whether `text` was read, and without a syntax error.
bool reads(std::string_view language, std::string_view text) {
    const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser{ts_parser_new(),
                                                                        ts_parser_delete};
    EXPECT_TRUE(ts_parser_set_language(parser.get(), test::language(language).ts_language()));
    const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree{
        ts_parser_parse_string(parser.get(), nullptr, text.data(),
                               static_cast<std::uint32_t>(text.size())),
        ts_tree_delete};
    return tree != nullptr && !ts_node_has_error(ts_tree_root_node(tree.get()));
}

std::string text_of(const Nested& n, std::size_t depth) {
    std::string out(n.before);
    for (std::size_t i = 0; i < depth; ++i) {
        out += n.open;
    }
    for (std::size_t i = 0; i < depth; ++i) {
        out += n.close;
    }
    return out += n.after;
}

TEST(NestedText, TakesNoStackForEachLevel) {
    for (const auto& nested : nested_texts) {
        SCOPED_TRACE(nested.language);
        test::on_a_stack_of(std::size_t{1} << 20U,
                            [&] { (void)reads(nested.language, text_of(nested, 100'000)); });
    }
}

TEST(NestedText, IsReadAtTheDepthPeopleWrite) {
    for (const auto& nested : nested_texts) {
        SCOPED_TRACE(nested.language);
        for (const std::size_t depth : {1U, 2U, 3U, 20U}) {
            EXPECT_TRUE(reads(nested.language, text_of(nested, depth))) << depth << " deep";
        }
    }
}

} // namespace
