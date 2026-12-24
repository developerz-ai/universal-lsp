// Hover shows the whole doc comment of a definition, whatever its language writes one with.
#include "lsp_navigation_fixture.hpp"

namespace ulsp::test {
namespace {

struct Documented {
    std::string_view file;
    std::string_view language;
    std::string_view text;
    std::uint32_t line; // of the name hovered over
    std::uint32_t column;
};

const std::vector<Documented>& documented() {
    static const std::vector<Documented> all{
        {"docs/lid.rs", "rust", "/// Opens it.\n///\n/// Twice.\n#[inline]\npub fn open_lid() {}\n",
         4, 8},
        {"docs/Lid.java", "java",
         "class Lid {\n  /**\n   * Opens it.\n   *\n   * Twice.\n   */\n  @Deprecated\n"
         "  void openLid() {}\n}\n",
         7, 8},
        {"docs/lid.cpp", "cpp",
         "/// Opens it.\n///\n/// Twice.\ntemplate <class T>\nint open_lid(T lid) { return 1; }\n",
         4, 5},
        {"docs/lid.go", "go", "package p\n\n// Opens it.\n//\n// Twice.\ntype OpenLid struct{}\n",
         5, 6},
        {"docs/lid.rb", "ruby",
         "class Lid\n  # Opens it.\n  #\n  # Twice.\n  def open_lid\n  end\nend\n", 4, 7},
        {"docs/lid.ex", "elixir",
         "defmodule Lid do\n  @doc \"\"\"\n  Opens it.\n\n  Twice.\n  \"\"\"\n"
         "  @spec open_lid(atom) :: atom\n  def open_lid(x), do: x\nend\n",
         7, 8},
    };
    return all;
}

class LspHoverDocs : public LspNavigation {
protected:
    void SetUp() override {
        for (const auto& d : documented()) {
            spit(repo() / d.file, std::string(d.text));
        }
        LspNavigation::SetUp();
    }
};

TEST_F(LspHoverDocs, AreShownInFullForEveryLanguage) {
    for (const auto& d : documented()) {
        SCOPED_TRACE(d.file);
        const auto file = uri(std::string(d.file));
        open(file, std::string(d.text), std::string(d.language));
        const Reply hover = request("textDocument/hover", at(file, d.line, d.column));
        ASSERT_FALSE(hover.result().is_null()) << dump(hover);
        const auto value =
            std::string(hover.result().require("contents").require("value").as_string());
        EXPECT_TRUE(value.ends_with("\n\nOpens it.\n\nTwice.")) << value;
    }
}

} // namespace
} // namespace ulsp::test
