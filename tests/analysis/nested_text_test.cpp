// A comment in a comment, a template string in a template string: as deep as the file is long.
// The scanners of four grammars called themselves for each, and 120 KB of `(*` ended the published
// Linux binary, whose threads have 1 MiB of stack. And what Svelte's and Astro's read as JavaScript
// to find its end. See cmake/patches/nested-text.cmake.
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

/// Whether `text` was read, and without a syntax error. `last`: and that word of it, the last one,
/// as the name of an element.
bool reads(std::string_view language, std::string_view text, std::string_view last = {}) {
    const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser{ts_parser_new(),
                                                                        ts_parser_delete};
    EXPECT_TRUE(ts_parser_set_language(parser.get(), test::language(language).ts_language()));
    const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree{
        ts_parser_parse_string(parser.get(), nullptr, text.data(),
                               static_cast<std::uint32_t>(text.size())),
        ts_tree_delete};
    if (tree == nullptr || ts_node_has_error(ts_tree_root_node(tree.get()))) {
        return false;
    }
    if (last.empty()) {
        return true;
    }
    const auto begin = static_cast<std::uint32_t>(text.rfind(last));
    const auto end = begin + static_cast<std::uint32_t>(last.size());
    const auto node =
        ts_node_named_descendant_for_byte_range(ts_tree_root_node(tree.get()), begin, end);
    return std::string_view(ts_node_type(node)) == "tag_name" && ts_node_end_byte(node) == end;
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

// What each of the two takes for an expression ends at its last brace. A quote, a brace or a
// backtick that is taken for one, where it is none, ends it early or with the file.
constexpr std::array kExpressions{
    // escapes
    R"js(`a \` b`)js",
    R"js(`${a}\``)js",
    R"js(`\${`)js",
    R"js(`\\`)js",
    R"js("\"}" + '\'}')js",
    // comments
    R"js(`${/*/ ' */ a}`)js",
    R"js(`${/* } ` " */ a}`)js",
    R"js(`${/** ' **/ a}`)js",
    "`${a // it's }\n}`",
    R"js(a /*/ ' */ + b)js",
    R"js(a /** ' **/ + b)js",
    "a // it's }\n",
    // regexes, and what divides
    R"js(`${a.replace(/`/g, '')}`)js",
    R"js(`${a.replace(/["'}]/g, '')}`)js",
    R"js(`${a.replace(/\//g, '')}`)js",
    R"js(`${a.filter((b) => /[/"]/.test(b))}`)js",
    R"js(`${a / b}'${a / b}`)js",
    R"js(`${(a) / b / "c/'".length}`)js",
    R"js(a.replace(/"/g, '&quot;'))js",
    R"js(a.replace(/\//g, ''))js",
    R"js(a.replace(/\"/, ''))js",
    R"js(a.filter((b) => /'/.test(b)))js",
    R"js(a ? /"/ : /'/)js",
    R"js(a / b + "'" / 2)js",
    R"js(a[0] / 2 + `'` / 3)js",
    // a sign between two values, and one that ends its own
    R"js('a' + /["'}]/.source)js",
    R"js(`${'a' + /`/.source}`)js",
    R"js(a++ + /'/.source)js",
    R"js(a++ / b + "'" / 2)js",
    R"js(`${a-- / b}'${a ++ / b}`)js",
    // a word that waits for a value, and one that is none
    R"js((() => { return /`/.test(a); })())js",
    R"js(`${(() => { return /`/.test(a); })()}`)js",
    R"js((() => { return /["}]/.test(a); })())js",
    R"js(typeof /'/ + `${typeof /'/}`)js",
    R"js(returned / b + "'" / 2)js",
    R"js(a.in / b + "'" / 2)js",
    // TypeScript's `a!` is a value
    R"js(a! / b + "'" / 2)js",
    R"js(`${a! / b}'${a[0]! / b}`)js",
    R"js(!/'/.test(a))js",
    // one in another
    R"js(`a${`b${`c`}`}`)js",
    R"js(`${`'`} "`)js",
    R"js(`${{ a: { b: '}' } }}`)js",
};

struct Host {
    std::string_view language;
    std::string_view before;
    std::string_view after;
};

constexpr std::array kHosts{
    Host{"astro", "---\nconst a = ", ";\n---\n<Last/>\n"},
    Host{"astro", "<p title={", "}/><Last/>\n"},
    Host{"astro", "<div>{", "}</div><Last/>\n"},
    Host{"svelte", "<p>{", "}</p><Last/>\n"},
    Host{"svelte", "<p title={", "}/><Last/>\n"},
    Host{"svelte", "{#if ", "}a{/if}<Last/>\n"},
    Host{"svelte", "{#each ", " as b}a{/each}<Last/>\n"},
    Host{"svelte", "{#snippet f(a = ", ")}a{/snippet}<Last/>\n"},
};

TEST(NestedText, EndsAnExpressionWhereItEnds) {
    for (const auto& host : kHosts) {
        for (const std::string_view expression : kExpressions) {
            const auto text =
                std::string(host.before) + std::string(expression) + std::string(host.after);
            EXPECT_TRUE(reads(host.language, text, "Last")) << host.language << ": " << text;
        }
    }
}

} // namespace
