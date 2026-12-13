// typeDefinition where one name is declared more than once: the declaration
// the cursor's position sees has the type (Bindings::region).
#include "lsp_navigation_fixture.hpp"

namespace ulsp::test {
namespace {

class LspTypeDefinition : public LspNavigation {
protected:
    void SetUp() override {
        LspNavigation::SetUp();
        open(uri(file_), text_, "typescript");
    }

    /// Asks at the last `item` of `line`, counted in UTF-16 units as clients do.
    std::vector<Loc> type_at(std::uint32_t line) {
        std::size_t begin = 0;
        for (std::uint32_t i = 0; i < line; ++i) {
            begin = text_.find('\n', begin) + 1;
        }
        const auto row = std::string_view(text_).substr(begin, text_.find('\n', begin) - begin);
        std::uint32_t column = 0;
        for (const char c : row.substr(0, row.rfind("item"))) {
            const auto byte = static_cast<unsigned char>(c);
            column += byte >= 0xF0 ? 2 : (byte & 0xC0U) == 0x80U ? 0 : 1;
        }
        const Reply r = request("textDocument/typeDefinition", at(uri(file_), line, column));
        EXPECT_EQ(r.error(), 0) << r.message();
        return r.result().is_null() ? std::vector<Loc>{} : locations(r);
    }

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
    const std::vector<Loc> alpha_{{file_, 0, 6}};
    const std::vector<Loc> beta_{{file_, 1, 6}};
};

TEST_F(LspTypeDefinition, EachFunctionHasItsOwnVariable) {
    EXPECT_EQ(type_at(2), alpha_);
    EXPECT_EQ(type_at(3), beta_);
}

TEST_F(LspTypeDefinition, AClosureParameterShadowsOnlyInsideTheClosure) {
    EXPECT_EQ(type_at(5), beta_);
    EXPECT_EQ(type_at(6), alpha_);
}

TEST_F(LspTypeDefinition, EachBlockHasItsOwnVariableAlsoAfterAnEmoji) {
    EXPECT_EQ(type_at(9), alpha_);
    EXPECT_EQ(type_at(10), beta_);
}

TEST_F(LspTypeDefinition, OutsideEveryDeclarationTheTypeIsUnknown) {
    EXPECT_EQ(type_at(11), std::vector<Loc>{});
    EXPECT_EQ(type_at(18), std::vector<Loc>{});
}

TEST_F(LspTypeDefinition, AVariableGivenTwoTypesHasNoKnownOne) {
    EXPECT_EQ(type_at(16), std::vector<Loc>{});
}

} // namespace
} // namespace ulsp::test
