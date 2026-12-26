// The key of an Elixir struct: a rename changes the key wherever a pattern or `%Till{}` says it
// is that struct's, and no variable of its name; one it cannot tell stops it.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;

/// `text` with each `@@` as `key`.
std::string keyed(std::string text, const std::string& key) {
    for (auto at = text.find("@@"); at != std::string::npos; at = text.find("@@", at)) {
        text.replace(at, 2, key);
    }
    return text;
}

const std::map<std::string, std::string> kFiles{
    {"till.ex", "defmodule Shop.Till do\n"
                "  @enforce_keys [:@@]\n"
                "  @type t :: %__MODULE__{@@: integer(), open?: boolean()}\n"
                "  defstruct [:@@, open?: true]\n"
                "  def new(cash), do: %__MODULE__{@@: cash}\n"
                "  def add(%__MODULE__{} = t, n), do: %{t | @@: t.@@ + n}\n"
                "end\n"},
    {"desk.ex", "defmodule Desk do\n"
                "  alias Shop.Till\n"
                "  def count(tills), do: Enum.map(tills, fn %Till{@@: cash} -> cash end)\n"
                "  def close(%Till{} = till), do: %Till{till | @@:\n    0}\n"
                "  def swap({:ok, till = %Shop.Till{}}) do\n"
                "    cash = till.@@\n    struct!(Shop.Till, @@: -cash)\n"
                "  end\n"
                "end\n"}};

class EngineMcpStructKeyRename : public ulsp::test::McpFixture {
protected:
    void write(const std::string& more = {}) {
        for (const auto& [path, text] : kFiles) {
            spit(repo() / path, keyed(text, "cash"));
        }
        if (!more.empty()) {
            spit(repo() / "more.ex", more);
        }
        start();
    }
};

TEST_F(EngineMcpStructKeyRename, EveryKeyAndNothingElse) {
    write("defmodule Purse do\n  defstruct cash: 0\n"
          "  def empty(%Purse{} = p), do: %{p | cash: p.cash - 1}\nend\n");
    const auto r =
        call("rename", R"({"handle":"Shop.Till.cash","new_name":"balance","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    for (const auto& [path, text] : kFiles) {
        EXPECT_EQ(slurp(repo() / path), keyed(text, "balance")) << r.text;
    }
}

class EngineMcpStructKeyDoubt : public EngineMcpStructKeyRename,
                                public testing::WithParamInterface<std::string> {};

TEST_P(EngineMcpStructKeyDoubt, StopsTheRename) {
    const auto more = "defmodule More do\n  alias Shop.Till\n  " + GetParam() + "\nend\n";
    write(more);
    const auto r =
        call("rename", R"({"handle":"Shop.Till.cash","new_name":"balance","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    const auto line = 2 + std::ranges::count(GetParam(), '\n');
    EXPECT_NE(r.text.find("more.ex:" + std::to_string(line + 1)), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "more.ex"), more);
    EXPECT_EQ(slurp(repo() / "till.ex"), keyed(kFiles.at("till.ex"), "cash"));
}

INSTANTIATE_TEST_SUITE_P(
    Uses, EngineMcpStructKeyDoubt,
    testing::Values("def f(t), do: t.cash", "def f(ts), do: Enum.map(ts, & &1.cash)",
                    "def f(t), do: t.till.cash", "def f(t), do: g(t).cash",
                    "def f(t), do: %{t | cash: 1}", "def f(%{cash: c}), do: c",
                    "def f(t), do: Map.put(t, :cash, 1)", "def f(t), do: Map.get(t, :cash)",
                    "def f(), do: raise(Till, cash: 1)", "def f(), do: %Till{:cash => 1}",
                    "def f(t), do: ~H\"{@till.cash}\"",
                    "def f(%Till{} = t), do: [t.cash, Enum.map(g(t), fn t -> t.cash end)]",
                    "def f(), do: 1\nend\ndefmodule Web do\n  use Shop.Web\n"
                    "  def f(), do: %Till{cash: 1}"));

/// Of `body`, in a module that has the alias: what the rename leaves it as.
class EngineMcpStructKeyInOneFunction : public EngineMcpStructKeyRename,
                                        public testing::WithParamInterface<std::string> {};

// One function writes the key several ways, and those of other structs beside it: whole module
// names tell them apart, not their last word.
TEST_P(EngineMcpStructKeyInOneFunction, TellsTheKeysApart) {
    const auto more = [](const std::string& key) {
        return "defmodule Admin.Till do\n  defstruct cash: 0\nend\n"
               "defmodule More do\n  alias Shop.Till\n  alias Shop.Till, as: T\n  " +
               keyed(GetParam(), key) + "\nend\n";
    };
    write(more("cash"));
    const auto r =
        call("rename", R"({"handle":"Shop.Till.cash","new_name":"balance","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "more.ex"), more("balance")) << r.text;
}

INSTANTIATE_TEST_SUITE_P(
    Bodies, EngineMcpStructKeyInOneFunction,
    testing::Values("def f(%Till{} = t), do: [t.@@, %Shop.Till{@@: 1}, %T{t | @@: 2}]",
                    "def f(%Till{} = t), do: [t.@@, %Admin.Till{cash: 1}]",
                    "def f(%Admin.Till{} = t), do: [t.cash, %Till{@@: t.cash}]",
                    "def f(%Till{} = t), do: %Plug.Conn{cash: t.@@}",
                    "def f(), do: %Plug.Conn{cash: 1}", "def f(%Till{@@: cash}), do: cash(cash)"));

TEST_F(EngineMcpStructKeyRename, RelationsListsWhoReadsAndWritesIt) {
    write();
    const auto r = call("relations", R"({"handle":"Shop.Till.cash","direction":"references"})");
    for (const std::string user :
         {"Shop.Till.new", "Shop.Till.add", "Desk.count", "Desk.close", "Desk.swap"}) {
        EXPECT_NE(r.text.find(user), std::string::npos) << user << '\n' << r.text;
    }
}

} // namespace
