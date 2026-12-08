// Every compiled-in grammar's external scanner runs through the vendored runtime.
// Vendored scanner.c files define create/destroy/scan/serialize/deserialize with
// empty `()`, an unprototyped C function type distinct from tree-sitter's
// prototyped callbacks (e.g. `void *(*create)(void)`). CMake now forces the
// prototyped declarations before those definitions; parsing a seed that reaches
// the scanner is what proves it. Under clang ASan+UBSan with
// -fno-sanitize-recover=all, an unprototyped callback aborts at parser.c:375.
#include "analysis/grammars.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string_view>

// tree-sitter keeps TSLanguage opaque in api.h, but lib/src/parser.h defines the
// layout, including the callback types the parser calls through. This local
// mirror lets the test read the scanner callback pointers of each parser's
// language; it must match the pinned runtime ABI.
static_assert(sizeof(TSSymbol) == sizeof(std::uint16_t));
static_assert(sizeof(TSStateId) == sizeof(std::uint16_t));
struct TSLexer;

namespace {

using ulsp::analysis::Grammar;

struct ScannerCallbacks {
    const bool* states;
    const TSSymbol* symbol_map;
    void* (*create)(void);
    void (*destroy)(void*);
    bool (*scan)(void*, TSLexer*, const bool*);
    unsigned (*serialize)(void*, char*);
    void (*deserialize)(void*, const char*, unsigned);
};

struct LanguageLayout {
    std::uint32_t abi_version;
    std::uint32_t symbol_count;
    std::uint32_t alias_count;
    std::uint32_t token_count;
    std::uint32_t external_token_count;
    std::uint32_t state_count;
    std::uint32_t large_state_count;
    std::uint32_t production_id_count;
    std::uint32_t field_count;
    std::uint16_t max_alias_sequence_length;
    const std::uint16_t* parse_table;
    const std::uint16_t* small_parse_table;
    const std::uint32_t* small_parse_table_map;
    const void* parse_actions;
    const char* const* symbol_names;
    const char* const* field_names;
    const void* field_map_slices;
    const void* field_map_entries;
    const void* symbol_metadata;
    const TSSymbol* public_symbol_map;
    const TSSymbol* alias_map;
    const TSSymbol* alias_sequences;
    const void* lex_modes;
    bool (*lex_fn)(TSLexer*, TSStateId);
    bool (*keyword_lex_fn)(TSLexer*, TSStateId);
    TSSymbol keyword_capture_token;
    ScannerCallbacks external_scanner;
};

struct ParserDeleter {
    void operator()(TSParser* p) const noexcept { ts_parser_delete(p); }
};

struct TreeDeleter {
    void operator()(TSTree* t) const noexcept { ts_tree_delete(t); }
};

using ParserPtr = std::unique_ptr<TSParser, ParserDeleter>;
using TreePtr = std::unique_ptr<TSTree, TreeDeleter>;

// CMake's internal lexer cannot match bracket arguments; only its external
// scanner can. The `=*` forms exercise serialize/deserialize on an interrupted
// parse, and if()/endif() makes the tree a valid CMake file.
constexpr std::string_view kCMakeSeed = "if([[ULSP_SCANNER_TEST]])\n"
                                        "  message(STATUS [==[nested [=[bracket]=] text]==])\n"
                                        "endif()\n";

// One representative seed per language. Parsing all of them through a real
// ts_parser covers every scanner, not just CMake's; a future grammar with an
// external scanner needs a seed here to be exercised.
const std::map<std::string_view, std::string_view>& seeds() {
    static const std::map<std::string_view, std::string_view> table{
        {"c", "int f(void) { return 1; }\n"},
        {"cpp", "class Foo { public: int bar() const { return 1; } };\n"},
        {"javascript", "function f() { return `hi`; }\n"},
        {"typescript", "interface S { area(): number; }\n"},
        {"tsx", "function App() { return <div>hi</div>; }\n"},
        {"python", "def f(x):\n    if x:\n        return x\n    return 0\n"},
        {"lua", "local function f()\n  return 1\nend\n"},
        {"ruby", "class Foo\n  def bar\n    1\n  end\nend\n"},
        {"rust", "fn main() { let x = 1; }\n"},
        {"go", "package main\nfunc main() {}\n"},
        {"java", "class C { void f() {} }\n"},
        {"json", "{\"a\": [1, 2]}\n"},
        {"bash", "greet() { echo \"hi $1\"; }\n"},
        {"markdown", "# Title\n\n## Section\n"},
        {"astro", "---\nconst x = 1;\n---\n<p>{x}</p>\n"},
        {"clojure", "(ns greet)\n(defn f [x] x)\n"},
        {"cmake", kCMakeSeed},
        {"csharp", "class C { int F() { return 1; } }\n"},
        {"css", ".a { color: red; }\n"},
        {"dart", "class C { int f() => 1; }\n"},
        {"dockerfile", "FROM alpine:3.20\nRUN echo hi\n"},
        {"elixir", "defmodule M do\n  def f, do: 1\nend\n"},
        {"elm", "module M exposing (f)\nf x = x + 1\n"},
        {"erb", "<% if x %>\n  <p>hi</p>\n<% end %>\n"},
        {"erlang", "-module(m).\nf() -> 1.\n"},
        {"gdscript", "func f():\n\treturn 1\n"},
        {"graphql", "type Query { greeting: String }\n"},
        {"haskell", "module M where\nf x = x + 1\n"},
        {"hcl", "variable \"x\" { default = 1 }\n"},
        {"html", "<main><p>hi</p></main>\n"},
        {"julia", "function f(x)\n    return x\nend\n"},
        {"kotlin", "class C { fun f(): Int = 1 }\n"},
        {"luau", "local function f()\n\treturn 1\nend\n"},
        {"make", "CC = cc\nall: main.o\n\t$(CC) -o app main.o\n"},
        {"nix", "{ f = x: x; }\n"},
        {"objc", "@implementation C\n- (int)f { return 1; }\n@end\n"},
        {"ocaml", "let f x = x + 1\n"},
        {"perl", "package M;\nsub f { return 1; }\n1;\n"},
        {"php", "<?php\nclass C { function f() { return 1; } }\n"},
        {"powershell", "function Get-Greeting {\n  \"hi\"\n}\n"},
        {"proto", "syntax = \"proto3\";\nmessage M { string name = 1; }\n"},
        {"r", "f <- function(x) {\n  paste(x)\n}\n"},
        {"scala", "class C { def f(x: Int): Int = x }\n"},
        {"scss", "$gap: 8px;\n.a { padding: $gap; }\n"},
        {"solidity", "contract C { function f() public pure returns (uint) { return 1; } }\n"},
        {"sql", "CREATE TABLE t (id INT);\nSELECT id FROM t;\n"},
        {"svelte", "<script>\n  let x = 1;\n</script>\n<p>{x}</p>\n"},
        {"swift", "class C { func f() -> Int { return 1 } }\n"},
        {"toml", "[package]\nname = \"ulsp\"\n"},
        {"vue", "<script setup>\nconst x = 1;\n</script>\n<template><p>{{ x }}</p></template>\n"},
        {"yaml", "name: ulsp\ntags:\n  - one\n"},
        {"zig", "fn f(x: i32) i32 { return x; }\n"},
    };
    return table;
}

std::string_view scanner_seed(std::string_view id) {
    const auto it = seeds().find(id);
    return it == seeds().end() ? std::string_view{} : it->second;
}

TEST(AnalysisGrammarScanner, ExternalScannerCallbacksAreConformant) {
    for (const Grammar& g : ulsp::analysis::grammars()) {
        ASSERT_NE(g.language, nullptr) << g.id;
        const auto* language = reinterpret_cast<const LanguageLayout*>(g.language);
        if (language->external_token_count == 0)
            continue; // no external scanner in this grammar
        EXPECT_NE(language->external_scanner.create, nullptr) << g.id;
        EXPECT_NE(language->external_scanner.destroy, nullptr) << g.id;
        EXPECT_NE(language->external_scanner.scan, nullptr) << g.id;
    }
}

TEST(AnalysisGrammarScanner, ParsesEveryGrammarThroughItsExternalScanner) {
    for (const Grammar& g : ulsp::analysis::grammars()) {
        const std::string_view seed = scanner_seed(g.id);
        ASSERT_FALSE(seed.empty()) << g.id << ": add a parse seed for this grammar";
        const ParserPtr parser{ts_parser_new()};
        ASSERT_NE(parser, nullptr) << g.id;
        ASSERT_TRUE(ts_parser_set_language(parser.get(), g.language)) << g.id;
        const TreePtr tree{ts_parser_parse_string(parser.get(), nullptr, seed.data(),
                                                  static_cast<std::uint32_t>(seed.size()))};
        ASSERT_NE(tree, nullptr) << g.id;
        if (kCMakeSeed == seed) {
            // The CMake scanner is the seed this regression must exercise.
            EXPECT_FALSE(ts_node_has_error(ts_tree_root_node(tree.get()))) << g.id;
        }
    }
}

} // namespace
