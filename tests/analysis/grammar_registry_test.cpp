// Every grammar compiled in from third_party/manifest.json must load, speak an ABI
// the vendored runtime accepts, parse a representative snippet cleanly, and carry
// tags/highlights queries that compile against it. A grammar added to the manifest
// without a snippet below fails `EverySnippetHasAGrammar...` — on purpose.
#include "analysis/grammars.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>

namespace {

using ulsp::analysis::Grammar;

struct ParserDeleter {
    void operator()(TSParser* p) const noexcept { ts_parser_delete(p); }
};

struct TreeDeleter {
    void operator()(TSTree* t) const noexcept { ts_tree_delete(t); }
};

struct QueryDeleter {
    void operator()(TSQuery* q) const noexcept { ts_query_delete(q); }
};

struct CursorDeleter {
    void operator()(TSQueryCursor* c) const noexcept { ts_query_cursor_delete(c); }
};

using ParserPtr = std::unique_ptr<TSParser, ParserDeleter>;
using TreePtr = std::unique_ptr<TSTree, TreeDeleter>;
using QueryPtr = std::unique_ptr<TSQuery, QueryDeleter>;
using CursorPtr = std::unique_ptr<TSQueryCursor, CursorDeleter>;

// One snippet per language; each must define at least one tag-able name.
const std::map<std::string_view, std::string_view>& snippets() {
    static const std::map<std::string_view, std::string_view> table{
        {"c", "int add(int a, int b) { return a + b; }\n"},
        {"cpp", "namespace n { class Foo { public: int bar() const { return 1; } }; }\n"},
        {"javascript",
         "function greet(name) { return `hi ${name}`; }\nconst el = <b>{greet('x')}</b>;\n"},
        {"typescript", "interface Shape { area(): number; }\nfunction size(s: Shape): number { "
                       "return s.area(); }\n"},
        {"tsx", "function App(props: { name: string }) { return <div>{props.name}</div>; }\n"},
        {"python",
         "class Greeter:\n    def greet(self, name: str) -> str:\n        return f\"hi {name}\"\n"},
        {"lua", "local function add(a, b)\n  return a + b\nend\nprint(add(1, 2))\n"},
        {"ruby", "class Greeter\n  def greet(name)\n    \"hi #{name}\"\n  end\nend\n"},
        {"rust",
         "struct Point { x: i32 }\nfn main() { let p = Point { x: 1 }; println!(\"{}\", p.x); }\n"},
        {"go", "package main\n\nfunc add(a, b int) int { return a + b }\n"},
        {"java", "class Greeter { String greet(String name) { return \"hi \" + name; } }\n"},
        {"json", "{\"name\": \"ulsp\", \"tags\": [1, 2.5, true, null]}\n"},
        {"bash", "greet() {\n  echo \"hi $1\"\n}\ngreet world\n"},
        {"markdown", "# Title\n\nSome *text*.\n\n## Section\n\n- item\n"},
    };
    return table;
}

TreePtr parse(const Grammar& g, std::string_view text) {
    const ParserPtr parser{ts_parser_new()};
    EXPECT_TRUE(ts_parser_set_language(parser.get(), g.language)) << g.id;
    return TreePtr{ts_parser_parse_string(parser.get(), nullptr, text.data(),
                                          static_cast<uint32_t>(text.size()))};
}

QueryPtr compile(const Grammar& g, std::string_view source, std::string_view kind) {
    uint32_t error_offset = 0;
    TSQueryError error = TSQueryErrorNone;
    QueryPtr query{ts_query_new(g.language, source.data(), static_cast<uint32_t>(source.size()),
                                &error_offset, &error)};
    EXPECT_NE(query, nullptr) << g.id << " " << kind << " query error " << error << " at byte "
                              << error_offset << ": " << source.substr(error_offset, 80);
    return query;
}

TEST(AnalysisGrammarRegistry, EverySnippetHasAGrammarAndEveryGrammarASnippet) {
    std::set<std::string_view> registered;
    for (const Grammar& g : ulsp::analysis::grammars()) {
        EXPECT_TRUE(registered.insert(g.id).second) << "duplicate grammar id " << g.id;
    }
    std::set<std::string_view> expected;
    for (const auto& [id, text] : snippets())
        expected.insert(id);
    EXPECT_EQ(registered, expected);
}

TEST(AnalysisGrammarRegistry, AbiIsWithinTheRuntimeRange) {
    for (const Grammar& g : ulsp::analysis::grammars()) {
        ASSERT_NE(g.language, nullptr) << g.id;
        const uint32_t abi = ts_language_abi_version(g.language);
        EXPECT_GE(abi, static_cast<uint32_t>(TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION)) << g.id;
        EXPECT_LE(abi, static_cast<uint32_t>(TREE_SITTER_LANGUAGE_VERSION)) << g.id;
    }
}

TEST(AnalysisGrammarRegistry, ParsesItsSnippetWithoutErrors) {
    for (const Grammar& g : ulsp::analysis::grammars()) {
        const TreePtr tree = parse(g, snippets().at(g.id));
        ASSERT_NE(tree, nullptr) << g.id;
        const TSNode root = ts_tree_root_node(tree.get());
        char* sexp = ts_node_string(root);
        EXPECT_FALSE(ts_node_has_error(root)) << g.id << ": " << sexp;
        std::free(sexp); // ts_node_string hands back malloc'd memory
    }
}

TEST(AnalysisGrammarRegistry, HighlightsQueryCompiles) {
    for (const Grammar& g : ulsp::analysis::grammars()) {
        EXPECT_FALSE(g.highlights_query.empty()) << g.id;
        compile(g, g.highlights_query, "highlights");
    }
}

TEST(AnalysisGrammarRegistry, TagsQueryCompilesAndNamesSomethingInTheSnippet) {
    for (const Grammar& g : ulsp::analysis::grammars()) {
        const QueryPtr query = compile(g, g.tags_query, "tags");
        if (!query)
            continue;
        const TreePtr tree = parse(g, snippets().at(g.id));
        const CursorPtr cursor{ts_query_cursor_new()};
        ts_query_cursor_exec(cursor.get(), query.get(), ts_tree_root_node(tree.get()));

        int names = 0;
        TSQueryMatch match;
        while (ts_query_cursor_next_match(cursor.get(), &match)) {
            for (uint16_t i = 0; i < match.capture_count; ++i) {
                uint32_t len = 0;
                const char* capture =
                    ts_query_capture_name_for_id(query.get(), match.captures[i].index, &len);
                if (std::string_view{capture, len} == "name")
                    ++names;
            }
        }
        EXPECT_GT(names, 0) << g.id << ": tags.scm captured no @name in its snippet";
    }
}

TEST(AnalysisGrammarRegistry, FindsByIdAndRejectsUnknown) {
    const Grammar* tsx = ulsp::analysis::find_grammar("tsx");
    ASSERT_NE(tsx, nullptr);
    EXPECT_EQ(tsx->id, "tsx");
    EXPECT_EQ(ulsp::analysis::find_grammar("cobol"), nullptr);
}

} // namespace
