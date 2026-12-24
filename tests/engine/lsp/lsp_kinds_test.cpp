// The kind of a definition (ADR 0025) as the protocol says it: `documentSymbol`'s
// SymbolKind and `completion`'s CompletionItemKind. The switches behind both have no
// `default`; that each number is the protocol's own for the idea is here.
#include "lsp_fixture.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <utility>

namespace ulsp::test {
namespace {

constexpr const char* rust = "pub const CONSTANT_A: u8 = 1;\nstatic mut VARIABLE_A: u8 = 0;\n"
                             "type AliasA = u8;\nmacro_rules! macro_a { () => {}; }\n"
                             "enum EnumA { MemberA }\nstruct StructA { field_a: u8 }\n"
                             "trait TraitA { fn method_a(&self); }\nmod module_a {}\n"
                             "fn function_a() { a }\n";

class LspKinds : public LspFixture {
protected:
    void SetUp() override {
        // The fixture's NullWatcher cannot report files added after the initial scan.
        spit(repo() / "kinds.rs", rust);
        start(R"(["utf-16"])");
        settle_index();
    }

    std::map<std::string, std::int64_t> offered(const std::string& u, std::uint32_t line,
                                                std::uint32_t column) {
        std::map<std::string, std::int64_t> out;
        const Reply r = request("textDocument/completion", at(u, line, column));
        for (const auto& item : r.result().require("items").elements()) {
            out[std::string(item.require("label").as_string())] = item.require("kind").as_int();
        }
        return out;
    }
};

TEST_F(LspKinds, OfTheSymbolsOfAFile) {
    const auto u = uri("kinds.rs");
    open(u, rust, "rust");
    std::map<std::string, std::int64_t> kinds;
    const auto visit = [&](const auto& self, const rpc::JsonValue& symbols) -> void {
        for (const auto& symbol : symbols.elements()) {
            kinds[std::string(symbol.require("name").as_string())] =
                symbol.require("kind").as_int();
            if (const auto children = symbol.field("children"); children.present()) {
                self(self, children);
            }
        }
    };
    const Reply r =
        request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + u + R"("}})");
    visit(visit, r.result());
    EXPECT_EQ(kinds, (std::map<std::string, std::int64_t>{{"module_a", 2},
                                                          {"method_a", 6},
                                                          {"field_a", 8},
                                                          {"EnumA", 10},
                                                          {"TraitA", 11},
                                                          {"function_a", 12},
                                                          {"macro_a", 12},
                                                          {"VARIABLE_A", 13},
                                                          {"CONSTANT_A", 14},
                                                          {"MemberA", 22},
                                                          {"StructA", 23},
                                                          {"AliasA", 26}}));
}

// Offered in the file itself and, by the index, in another.
TEST_F(LspKinds, OfWhatCompletionOffers) {
    const std::map<std::string, std::int64_t> want{
        {"method_a", 2},   {"function_a", 3},  {"macro_a", 3},  {"field_a", 5},
        {"VARIABLE_A", 6}, {"TraitA", 8},      {"module_a", 9}, {"EnumA", 13},
        {"MemberA", 20},   {"CONSTANT_A", 21}, {"StructA", 22}, {"AliasA", 25}};
    const auto here = uri("kinds.rs");
    open(here, rust, "rust");
    const auto in_file = offered(here, 8, 18);
    for (const auto& [name, kind] : want) {
        ASSERT_TRUE(in_file.contains(name)) << name;
        EXPECT_EQ(in_file.at(name), kind) << name;
    }
    const auto there = uri("other.rs");
    open(there, "", "rust");
    int version = 1;
    for (const auto& [name, kind] : want) {
        const auto typed = name.substr(0, name.size() - 1); // the whole name is not offered
        std::string change = R"({"textDocument":{"uri":")";
        change.append(there).append(R"(","version":)").append(std::to_string(++version));
        change.append(R"(},"contentChanges":[{"text":")").append(typed).append(R"("}]})");
        notify("textDocument/didChange", change);
        const auto elsewhere = offered(there, 0, static_cast<std::uint32_t>(typed.size()));
        ASSERT_TRUE(elsewhere.contains(name)) << name;
        EXPECT_EQ(elsewhere.at(name), kind) << name;
    }
}

} // namespace
} // namespace ulsp::test
