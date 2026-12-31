// Renames in which nothing is in doubt. An editor has no way past a refusal, so one of these is a
// symbol that it cannot rename at all.
#include "lsp_unsaved_fixture.hpp"

#include <optional>
#include <string>

namespace ulsp::test {
namespace {

class LspPlainRename : public LspBuffers {
protected:
    void SetUp() override {} // once there are files

    /// Every `name` of the files goes, from whichever of them it is asked.
    void goes_whole(const std::string& name) {
        const auto all = all_of(name);
        for (const auto& from : all) {
            EXPECT_EQ(renamed(from), std::optional(all)) << refusal(from);
        }
    }
};

TEST_F(LspPlainRename, OfAnElixirFunctionInClauses) {
    show({{"lib/till.ex", "defmodule Till do\n  @spec cut(integer) :: integer\n"
                          "  def cut(0), do: 0\n  def cut(n), do: cut(n - 1)\n\n"
                          "  def shut(n), do: shut(n, 1)\n  def shut(n, m), do: n + m\nend\n"},
          {"lib/box.ex", "defmodule Box do\n  def go, do: Till.cut(1)\nend\n"}});
    goes_whole("cut");
    EXPECT_EQ(renamed(spot("lib/till.ex", "shut", 2)),
              (Places{spot("lib/till.ex", "shut", 1), spot("lib/till.ex", "shut", 2)}));
}

// No class, no namespace and no template: read as C, its declaration was of no method.
TEST_F(LspPlainRename, OfAMethodOfAStructInAHeader) {
    show({{"src/till.h", "#pragma once\nstruct Till {\n  virtual int cut(int n) const;\n"
                         "  virtual ~Till() = default;\n};\n"},
          {"src/till.cpp", "#include \"till.h\"\nint Till::cut(int n) const { return n; }\n"},
          {"src/main.cpp", "#include \"till.h\"\nint main() {\n  Till till;\n"
                           "  return till.cut(2);\n}\n"}});
    goes_whole("cut");
}

TEST_F(LspPlainRename, OfAMethodOfRubyToAnotherQuestion) {
    show({{"lib/till.rb", "class Till\n  def cut?\n    true\n  end\n\n  def go\n"
                          "    cut? ? 1 : 2\n  end\nend\n\nTill.new.cut?\n"}});
    const auto [path, line, character] = spot("lib/till.rb", "cut?");
    const Reply reply = request("textDocument/rename",
                                R"({"textDocument":{"uri":")" + uri(path) + R"("},"position":)" +
                                    position(line, character) + R"(,"newName":"free?"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(edited_places(reply), all_of("cut?"));
    for (const auto& edit : reply.result().require("changes").require(uri(path)).elements()) {
        EXPECT_EQ(edit.require("newText").as_string(), "free?");
    }
}

// The declaration is in a header that is read as C. "From the definition itself" was no help to who
// took that for the definition.
TEST_F(LspPlainRename, ToldAtADeclarationWhereTheDefinitionIs) {
    show({{"src/till.h", "#pragma once\nstruct Till {\n  int cut(int n);\n};\n"},
          {"src/till.cpp", "#include \"till.h\"\nint Till::cut(int n) { return n; }\n"}});
    const auto why = refusal(spot("src/till.h", "cut"));
    EXPECT_NE(why.find("at the definition itself, src/till.cpp:2)"), std::string::npos) << why;
}

// Which of two it is nothing says, and each is named.
TEST_F(LspPlainRename, ToldAtAUseWhereTheDefinitionsAre) {
    show({{"shop/till.py", "class Till:\n    def cut(self):\n        return 1\n\n\nclass Desk:\n"
                           "    def cut(self):\n        return 2\n\n\ndef go(one):\n"
                           "    return one.cut()\n"}});
    const auto why = refusal(spot("shop/till.py", "cut", 2));
    EXPECT_NE(why.find("at the definition itself, shop/till.py:2, shop/till.py:7)"),
              std::string::npos)
        << why;
}

} // namespace
} // namespace ulsp::test
