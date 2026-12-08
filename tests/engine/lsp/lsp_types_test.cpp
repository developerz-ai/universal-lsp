// Tier 3 over the wire (plan 101 slice 20): hover carries the inferred type
// and why, inlay hints label unannotated declarations, for TypeScript and
// Lua; an unknown type is never shown.
#include "lsp_fixture.hpp"

namespace ulsp::test {
namespace {

class LspTypes : public LspFixture {
protected:
    void SetUp() override {
        spit(repo() / "src/typed.ts", ts_);
        spit(repo() / "lua/typed.lua", lua_);
        start();
        settle_index();
        ts_uri_ = uri("src/typed.ts");
        lua_uri_ = uri("lua/typed.lua");
        open(ts_uri_, ts_, "typescript");
        open(lua_uri_, lua_, "lua");
    }

    std::string hover(const std::string& doc, std::uint32_t line, std::uint32_t character) {
        const Reply r = request("textDocument/hover", at(doc, line, character));
        if (r.result().is_null()) {
            return "<null>";
        }
        return std::string(r.result().require("contents").require("value").as_string());
    }

    std::vector<std::string> hints(const std::string& doc) {
        const Reply r = request("textDocument/inlayHint",
                                R"({"textDocument":{"uri":")" + doc + R"("},"range":{"start":)" +
                                    position(0, 0) + R"(,"end":)" + position(100, 0) + "}}");
        std::vector<std::string> out;
        for (const auto& h : r.result().elements()) {
            out.push_back(std::to_string(h.require("position").require("line").as_uint32()) + ":" +
                          std::to_string(h.require("position").require("character").as_uint32()) +
                          std::string(h.require("label").as_string()));
        }
        return out;
    }

    const std::string ts_ = "class Point {\n"
                            "  x = 1;\n"
                            "}\n"
                            "const p = new Point();\n"
                            "const n = p.x * 2;\n"
                            "const anything = (globalThis as any).value;\n";
    const std::string lua_ = "local config = { retries = 3, name = \"app\" }\n"
                             "local retries = config.retries\n";
    std::string ts_uri_;
    std::string lua_uri_;
};

TEST_F(LspTypes, HoverShowsTheInferredTypeAndWhy) {
    // `p` on line 4: a local, no definition to show, a proven type.
    const auto value = hover(ts_uri_, 4, 10);
    EXPECT_NE(value.find("(type) Point"), std::string::npos) << value;
    EXPECT_NE(value.find("because:"), std::string::npos) << value;
    EXPECT_NE(value.find("new at 4:11"), std::string::npos) << value;
    // A member read off a class field.
    EXPECT_NE(hover(ts_uri_, 4, 12).find("(type) number"), std::string::npos);
    // Lua: a table field.
    EXPECT_NE(hover(lua_uri_, 1, 7).find("(type) number"), std::string::npos);
}

TEST_F(LspTypes, UnknownIsNeverShown) {
    EXPECT_EQ(hover(ts_uri_, 5, 8).find("(type)"), std::string::npos);
}

TEST_F(LspTypes, InlayHintsLabelUnannotatedDeclarations) {
    EXPECT_EQ(hints(ts_uri_), (std::vector<std::string>{"3:7: Point", "4:7: number"}));
    EXPECT_EQ(hints(lua_uri_), (std::vector<std::string>{"0:12: { name: string, retries: number }",
                                                         "1:13: number"}));
}

} // namespace
} // namespace ulsp::test
