// Completion offers a variable only where it is in scope, with the type the
// innermost declaration there gives it (FileFacts::binding_at).
#include "lsp_navigation_fixture.hpp"

namespace ulsp::test {
namespace {

class LspCompletionScope : public LspNavigation {
protected:
    void SetUp() override {
        LspNavigation::SetUp();
        open(uri(file_), text_, "typescript");
    }

    /// What is offered for `it|em`, the last `item` of `line`: each `item` with
    /// its detail. The column counts UTF-16 units, as clients do.
    std::vector<std::string> items_at(std::uint32_t line) {
        std::size_t begin = 0;
        for (std::uint32_t i = 0; i < line; ++i) {
            begin = text_.find('\n', begin) + 1;
        }
        const auto row = std::string_view(text_).substr(begin, text_.find('\n', begin) - begin);
        std::uint32_t column = 2;
        for (const char c : row.substr(0, row.rfind("item"))) {
            const auto byte = static_cast<unsigned char>(c);
            column += byte >= 0xF0 ? 2 : (byte & 0xC0U) == 0x80U ? 0 : 1;
        }
        const Reply r = request("textDocument/completion", at(uri(file_), line, column));
        EXPECT_EQ(r.error(), 0) << r.message();
        std::vector<std::string> out;
        for (const auto& offered : r.result().require("items").elements()) {
            if (offered.require("label").as_string() == "item") {
                const auto detail = offered.field("detail");
                out.emplace_back(detail.present() ? detail.as_string() : "");
            }
        }
        return out;
    }

    using Offered = std::vector<std::string>;
    const std::string file_ = "src/scopes.ts";
    const std::string text_ = "class Alpha {}\n"                                            // 0
                              "class Beta {}\n"                                             // 1
                              "function first(item: Alpha) { return item; }\n"              // 2
                              "function second(item: Beta) { return item; }\n"              // 3
                              "function nested(item: Alpha) {\n"                            // 4
                              "  run((item: Beta) => { return item; });\n"                  // 5
                              "  return item;\n"                                            // 6
                              "}\n"                                                         // 7
                              "function blocks() {\n"                                       // 8
                              "  { const item = new Alpha(); item.go(); }\n"                // 9
                              "  { const item = new Beta(); say(\"\U0001F600\", item); }\n" // 10
                              "  return item;\n"                                            // 11
                              "}\n"                                                         // 12
                              "function twice() {\n"                                        // 13
                              "  let item = new Alpha();\n"                                 // 14
                              "  item = new Beta();\n"                                      // 15
                              "  return item;\n"                                            // 16
                              "}\n"                                                         // 17
                              "item.go();\n";                                               // 18
};

TEST_F(LspCompletionScope, AVariableHasTheTypeOfItsOwnFunction) {
    EXPECT_EQ(items_at(2), Offered{"Alpha"});
    EXPECT_EQ(items_at(3), Offered{"Beta"});
}

TEST_F(LspCompletionScope, OnlyTheInnermostOfTwoVisibleVariablesIsOffered) {
    EXPECT_EQ(items_at(5), Offered{"Beta"});
    EXPECT_EQ(items_at(6), Offered{"Alpha"});
}

TEST_F(LspCompletionScope, EachBlockOffersItsOwnVariableAlsoAfterAnEmoji) {
    EXPECT_EQ(items_at(9), Offered{"Alpha"});
    EXPECT_EQ(items_at(10), Offered{"Beta"});
}

TEST_F(LspCompletionScope, AVariableOutOfScopeIsNotOffered) {
    EXPECT_EQ(items_at(11), Offered{}); // after both blocks
    EXPECT_EQ(items_at(18), Offered{}); // outside every function
}

TEST_F(LspCompletionScope, AVariableGivenTwoTypesIsOfferedWithoutOne) {
    EXPECT_EQ(items_at(16), Offered{""});
}

TEST_F(LspCompletionScope, AVariableHidesASameNamedDefinitionElsewhere) {
    const auto source = uri("src/hidden.ts");
    open(source,
         "class Alpha {}\n"
         "class Shelf { item() { return 1; } }\n"
         "function use(item: Alpha) { return item; }\n",
         "typescript");
    const Reply r = request("textDocument/completion", at(source, 2, 37));
    std::vector<std::string> details;
    for (const auto& offered : r.result().require("items").elements()) {
        if (offered.require("label").as_string() == "item") {
            details.emplace_back(offered.require("detail").as_string());
        }
    }
    EXPECT_EQ(details, Offered{"Alpha"});
}

TEST_F(LspCompletionScope, ATypedFieldIsStillOfferedAsAField) {
    const auto source = uri("src/field.ts");
    open(source,
         "class Alpha {}\n"
         "class Shelf {\n"
         "  item: Alpha;\n"
         "  use() { return this.item; }\n"
         "}\n",
         "typescript");
    const Reply r = request("textDocument/completion", at(source, 3, 24));
    std::vector<std::int64_t> kinds;
    for (const auto& offered : r.result().require("items").elements()) {
        if (offered.require("label").as_string() == "item") {
            kinds.push_back(offered.require("kind").as_int());
        }
    }
    EXPECT_EQ(kinds, std::vector<std::int64_t>{5}); // CompletionItemKind.Field
}

TEST_F(LspCompletionScope, AParameterDoesNotHideAMemberOfThis) {
    const auto source = uri("src/member.ts");
    open(source,
         "import { item } from './items';\n"
         "class Alpha {}\n"
         "class Beta {}\n"
         "class Shelf { item() { return 1; } use(item: Alpha) { this.item; } }\n"
         "class Box { item: Beta; use(item: Alpha) { this?.item; } }\n"
         "function all(item: Alpha) { return [...item]; }\n"
         "class Rack { item() { return 1; } use(item: Alpha) { this./* a. */item; } }\n"
         "class Desk { use(item: Alpha) { go(/* this. */item); } }\n",
         "typescript");
    const auto offered = [&](std::uint32_t line, std::uint32_t column) {
        const Reply r = request("textDocument/completion", at(source, line, column));
        std::vector<std::pair<std::int64_t, std::string>> out;
        for (const auto& item : r.result().require("items").elements()) {
            if (item.require("label").as_string() == "item") {
                const auto detail = item.field("detail");
                out.emplace_back(item.require("kind").as_int(),
                                 detail.present() ? std::string(detail.as_string()) : "");
            }
        }
        return out;
    };
    using Kinds = std::vector<std::pair<std::int64_t, std::string>>;
    EXPECT_EQ(offered(3, 61), (Kinds{{2, "item() (Shelf)"}}));   // CompletionItemKind.Method
    EXPECT_EQ(offered(4, 51), (Kinds{{5, "item: Beta (Box)"}})); // Field, with its own type
    EXPECT_EQ(offered(5, 41), (Kinds{{6, "Alpha"}})) << "a spread is no member access";
    EXPECT_EQ(offered(6, 68), (Kinds{{2, "item() (Rack)"}})) << "a comment is no token";
    EXPECT_EQ(offered(7, 48), (Kinds{{6, "Alpha"}}));
}

} // namespace
} // namespace ulsp::test
