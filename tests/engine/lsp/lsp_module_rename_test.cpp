// An editor's rename of an Elixir module takes what an `alias` calls it along, and stops where that
// is not proven: `Till.open(1)` below `alias Shop.Desk.Till` stayed as it was.
#include "lsp_navigation_fixture.hpp"

#include <functional>
#include <map>
#include <string>
#include <utility>

namespace ulsp::test {
namespace {

const std::string kTill = "defmodule Shop.Desk.Till do\n  def open(x), do: x\nend\n";

std::string edited(const Reply& reply, const std::string& file, const std::string& text) {
    std::map<std::size_t, std::pair<std::size_t, std::string>, std::greater<>> edits;
    const auto offset = [&](const rpc::JsonValue& position) {
        std::size_t at = 0;
        for (auto line = position.require("line").as_uint32(); line > 0; --line) {
            at = text.find('\n', at) + 1;
        }
        return at + position.require("character").as_uint32();
    };
    for (const auto& edit : reply.result().require("changes").require(file).elements()) {
        const auto range = edit.require("range");
        edits[offset(range.require("start"))] = {offset(range.require("end")),
                                                 std::string(edit.require("newText").as_string())};
    }
    std::string out = text;
    for (const auto& [begin, edit] : edits) {
        out.replace(begin, edit.first - begin, edit.second);
    }
    return out;
}

class LspModuleRename : public LspNavigation {
protected:
    void SetUp() override {} // once there are files

    void write(const std::string& use) {
        spit(repo() / "till.ex", kTill);
        spit(repo() / "use.ex", use);
        LspNavigation::SetUp();
        open(uri("till.ex"), kTill, "elixir");
    }

    Reply rename(const std::string& now) {
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + uri("till.ex") +
                                                  R"("},"position":)" + position(0, 12) +
                                                  R"(,"newName":")" + now + R"("})");
    }
};

TEST_F(LspModuleRename, TakesWhatAnAliasCallsIt) {
    const std::string use = "defmodule Use do\n  alias Shop.Desk.{Low, Till}\n"
                            "  @spec go(Till.t()) :: Till.t()\n"
                            "  def go(x), do: Till.open(Shop.Desk.Till.open(x))\nend\n";
    write(use);
    const auto reply = rename("Shop.Desk.One");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply), (std::set{uri("till.ex"), uri("use.ex")}));
    EXPECT_EQ(edited(reply, uri("till.ex"), kTill),
              "defmodule Shop.Desk.One do\n  def open(x), do: x\nend\n");
    EXPECT_EQ(edited(reply, uri("use.ex"), use),
              "defmodule Use do\n  alias Shop.Desk.{Low, One}\n"
              "  @spec go(One.t()) :: One.t()\n"
              "  def go(x), do: One.open(Shop.Desk.One.open(x))\nend\n");
}

TEST_F(LspModuleRename, TakesWhatStandsBehindItsParent) {
    const std::string use = "defmodule Use do\n  alias Shop.Desk\n  alias Desk.Till\n"
                            "  def go(x), do: [Desk.Till, Till.open(x)]\nend\n";
    write(use);
    const auto reply = rename("Shop.Desk.One");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply), (std::set{uri("till.ex"), uri("use.ex")}));
    EXPECT_EQ(edited(reply, uri("use.ex"), use),
              "defmodule Use do\n  alias Shop.Desk\n  alias Desk.One\n"
              "  def go(x), do: [Desk.One, One.open(x)]\nend\n");
}

// Of two that one block has the last is meant from there on.
TEST_F(LspModuleRename, LeavesWhatALaterAliasBinds) {
    const std::string rest = "  alias Shop.Other.Till\n  def go(x), do: Till.open(x)\nend\n";
    const std::string use = "defmodule Use do\n  alias Shop.Desk.Till\n" + rest;
    write(use);
    const auto reply = rename("Shop.Desk.One");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(edited(reply, uri("use.ex"), use),
              "defmodule Use do\n  alias Shop.Desk.One\n" + rest);
}

// The `else` of an `if` does not see what its `do` binds.
TEST_F(LspModuleRename, StopsWhereThatIsNotProven) {
    write("defmodule Use do\n  alias Shop.Desk.Till\n  def go(x) do\n    if x do\n"
          "      alias Shop.Other.Till\n      Till.open(1)\n    else\n      Till.open(2)\n"
          "    end\n  end\nend\n");
    const auto reply = rename("Shop.Desk.One");
    EXPECT_NE(reply.error(), 0);
    EXPECT_NE(reply.message().find("use.ex:8 (`Till` is not proven to mean it)"), std::string::npos)
        << reply.message();
    EXPECT_EQ(reply.message().find("use.ex:6"), std::string::npos) << reply.message();
}

TEST_F(LspModuleRename, StopsWhereAMacroMayBindIt) {
    spit(repo() / "kit.ex", "defmodule Kit do\n  defmacro __using__(_) do\n    quote do\n"
                            "      alias Shop.Desk.Till\n    end\n  end\nend\n");
    write("defmodule Use do\n  use Kit\n  def go(x), do: Till.open(x)\nend\n");
    const auto reply = rename("Shop.Desk.One");
    EXPECT_NE(reply.error(), 0);
    EXPECT_NE(reply.message().find("use.ex:3 (`Till` is not proven to mean it)"), std::string::npos)
        << reply.message();
}

TEST_F(LspModuleRename, TakesTheNameOfAModuleAlone) {
    write("defmodule Use do\nend\n");
    EXPECT_NE(rename("one").error(), 0);
    EXPECT_NE(rename("Shop..One").error(), 0);
}

// Rust finds title.rs by the name in `mod title;`, and the edits of an editor move no file.
TEST_F(LspModuleRename, IsRefusedForAModuleOfRustThatHasAFile) {
    const std::string lib = "mod title;\nmod inner {\n    pub fn deep() {}\n}\n";
    spit(repo() / "Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n");
    spit(repo() / "src/lib.rs", lib);
    spit(repo() / "src/title.rs", "pub fn text() {}\n");
    LspNavigation::SetUp();
    open(uri("src/lib.rs"), lib, "rust");
    const auto named = [&](std::uint32_t line) {
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + uri("src/lib.rs") +
                                                  R"("},"position":)" + position(line, 5) +
                                                  R"(,"newName":"heading"})");
    };
    const auto refused = named(0);
    EXPECT_NE(refused.error(), 0);
    EXPECT_NE(refused.message().find("src/title.rs"), std::string::npos) << refused.message();
    EXPECT_EQ(named(1).error(), 0); // its items are in it
}

} // namespace
} // namespace ulsp::test
