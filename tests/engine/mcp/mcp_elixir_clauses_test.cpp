// Elixir: the clauses of a name that take as many arguments are one function, with the head that
// gives its defaults, its `@spec` and whatever else names it by its arity. A rename writes them all
// and asks nothing; `open/2` is another function than `open/1`, and stays.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using Files = std::map<std::string, std::string>;

/// `@@` in a file is the name where the rename writes it; an `open` that is written out stays.
struct Renamed {
    std::string test;
    Files files;
    std::string handle = "Till.open";

    static std::string with(std::string text, const std::string& name) {
        for (auto at = text.find("@@"); at != std::string::npos; at = text.find("@@", at)) {
            text.replace(at, 2, name);
        }
        return text;
    }
};

std::ostream& operator<<(std::ostream& out, const Renamed& c) {
    return out << c.test;
}

/// A module of till.ex, with the lines of `body` in it.
Files till(const std::string& body) {
    return {{"till.ex", "defmodule Till do\n" + body + "end\n"}};
}

const std::vector<Renamed>& cases() {
    static const std::vector<Renamed> kCases{
        {"Clauses", till("  def @@(0), do: 0\n  def @@(n), do: @@(n - 1)\n\n"
                         "  def go, do: @@(1) + Enum.sum(Enum.map([1], &@@/1))\n")},
        {"ClausesWithOthersBetween",
         till("  def @@(0), do: 0\n  def shut(n), do: n\n  def @@(n), do: shut(n)\n")},
        {"ClausesWithABody", till("  def @@(n) when is_integer(n) do\n    n\n  end\n\n"
                                  "  def @@(n) when is_atom(n) do\n    n\n  end\n")},
        {"PrivateOnes", till("  @spec @@(integer) :: integer\n  defp @@(0), do: 0\n"
                             "  defp @@(n), do: n\n  def go, do: @@(1)\n")},
        {"Macros", till("  defmacro @@(0), do: 0\n  defmacro @@(n), do: n\n")},
        {"ASpec", till("  @doc \"To open it.\"\n  @spec @@(integer) :: integer\n"
                       "  def @@(n), do: n\n")},
        {"ASpecOfEach", till("  @spec @@(integer) :: integer\n  @spec @@(a) :: a when a: atom\n"
                             "  def @@(0), do: 0\n  def @@(n), do: n\n")},
        {"ASpecOfNoArgument", till("  @spec @@ :: integer\n  def @@, do: 1\n")},
        {"ASpecOverLines",
         till("  @spec @@(\n          %{low: integer, high: integer}, # two, one\n"
              "          (integer, atom -> {atom, any}),\n          <<_::8, _::_*8>>\n"
              "        ) :: integer\n  def @@(a, b, c), do: b.(a, c)\n  def open(a), do: a\n"),
         "Till.open/3"},
        {"ASpecWithQuotedAtoms",
         till("  @spec @@(:'a,b' | :'it\\'s, (') :: integer\n  def @@(n), do: n\n"
              "  def open(n, m), do: n + m\n"),
         "Till.open/1"},
        {"AHeadWithDefaults",
         till("  @spec @@(integer, integer) :: integer\n  def @@(n, m \\\\ 1)\n"
              "  def @@(0, _), do: 0\n  def @@(n, m), do: n + m\n"
              "  def go, do: @@(1) + @@(1, 2)\n")},
        {"AnotherArity",
         till("  @spec @@(integer) :: integer\n  def @@(0), do: 0\n  def @@(n), do: open(n, 1)\n\n"
              "  @spec open(integer, integer) :: integer\n  def open(n, 0), do: n\n"
              "  def open(n, m), do: @@(n + m)\n"),
         "Till.open/1"},
        // The clauses of `open/2` are two, and a call that means either is no edge to one.
        {"CallsOfAnotherArity",
         {{"till.ex", "defmodule Till do\n  def @@(n), do: n\n  def open(n, 0), do: n\n"
                      "  def open(n, m), do: n + m\n  def open(n, m, k), do: n + m + k\nend\n"},
          {"box.ex", "defmodule Box do\n  def one, do: Till.@@(1)\n  def two, do: Till.open(1, 2)\n"
                     "  def three, do: Till.open(1, 2, 3)\n"
                     "  def all, do: Till.@@(1) + Till.open(1, 2) + Till.open(1, 2, 3)\n"
                     "  def piped, do: 1 |> Till.open(2)\n  def alone, do: 1 |> Till.@@()\n"
                     "  def named, do: [&Till.@@/1, &Till.open/2]\n"
                     "  def applied, do: apply(Till, :open, [1, 2])\nend\n"}},
         "Till.open/1"},
        {"TheOnlyOneThatTakesAsMany",
         {{"till.ex", "defmodule Till do\n  def open(0), do: 0\n  def open(n), do: @@(n, 1, 2)\n"
                      "  def open(n, 0), do: n\n  def open(n, m), do: @@(n, m, 1)\n"
                      "  def @@(n, m, k), do: open(n) + open(m, k)\nend\n"},
          {"box.ex", "defmodule Box do\n  def go, do: Till.@@(1, 2, 3) + Till.open(1)\n"
                     "  def far, do: Till.open(1, 2)\nend\n"}},
         "Till.open/3"},
        {"DefaultsTakeFewer",
         {{"till.ex", "defmodule Till do\n  def @@(n, m \\\\ 1)\n  def @@(n, 0), do: n\n"
                      "  def @@(n, m), do: n + m\n  def open(n, 0, _), do: @@(n)\n"
                      "  def open(n, m, k), do: @@(n, m) + k\nend\n"},
          {"box.ex", "defmodule Box do\n  def go, do: Till.@@(1) + Till.@@(1, 2)\n"
                     "  def far, do: Till.open(1, 2, 3)\nend\n"}},
         "Till.open/2"},
        {"WhatNamesItByItsArity",
         till("  @compile {:inline, @@: 1, open: 2}\n"
              "  @dialyzer {:nowarn_function,\n             open: 2,\n             @@: 1}\n"
              "  def @@(n), do: n\n  def open(n, m), do: n + m\n  defoverridable @@: 1, open: 2\n"),
         "Till.open/1"},
        {"AnOptionOfAWordThatBeginsSo",
         till("  @compile_options [:warn, open: 1]\n  def @@(n), do: n\n"
              "  def open(n, m), do: n + m\n  def go, do: @compile_options\n"),
         "Till.open/1"},
        {"AKeyOfAnotherStatementOfTheLine",
         till("  @dialyzer {:nowarn_function, [@@: 1]}; plug :log, open: 1\n"
              "  @compile {:inline, @@: 1}; @opts [open: 1]\n  def @@(n), do: n\n"
              "  def open(n, m), do: n + m\n  def go, do: @opts\n"),
         "Till.open/1"},
        {"AKeyOfWhatACallMakes",
         till("  @compile {:inline, Keyword.keys(open: 1)}\n  def @@(n), do: n\n"
              "  def open(n, m), do: n + m\n"),
         "Till.open/1"},
        {"ANumberThatIsWorkedOut",
         till("  @compile {:inline, [open: 1 + 1]}\n  def @@(n), do: n\n"
              "  def open(n, m), do: n + m\n"),
         "Till.open/1"},
        // The number is not read as the 0 that it begins with.
        {"AnImportByAnArityWrittenAnotherWay",
         {{"till.ex", "defmodule Till do\n  def @@, do: 0\n  def open(n, m), do: n + m\nend\n"},
          {"box.ex", "defmodule Box do\n  import Till, only: [open: 0x2]\n"
                     "  def go, do: 1\nend\n"}},
         "Till.open/0"},
        {"AnImportByItsArity",
         {{"till.ex", "defmodule Till do\n  def @@(0), do: 0\n  def @@(n), do: n\n"
                      "  def open(n, m), do: n + m\nend\n"},
          {"box.ex", "defmodule Box do\n  import Till, only: [@@: 1, open: 2]\n"
                     "  def go, do: Till.@@(1)\nend\n"}},
         "Till.open/1"},
        {"AnotherModulesSpec",
         {{"till.ex", "defmodule Till do\n  def @@(n), do: n\nend\n"},
          {"box.ex", "defmodule Box do\n  @spec open(integer) :: integer\n"
                     "  def open(n), do: n\nend\n"}}},
        {"AProtocol",
         {{"till.ex", "defprotocol Till do\n  @spec @@(t) :: integer\n  def @@(t)\nend\n\n"
                      "defimpl Till, for: Integer do\n  def @@(0), do: 0\n  def @@(n), do: n\n"
                      "end\n"}}},
        {"ADelegate",
         {{"till.ex", "defmodule Till do\n  @spec @@(integer) :: integer\n"
                      "  defdelegate @@(n), to: Desk\n  def go, do: @@(1)\nend\n"},
          {"desk.ex", "defmodule Desk do\n  def @@(0), do: 0\n  def @@(n), do: n\n"
                      "  def open(n, m), do: n + m\nend\n"}}},
        {"WhatADelegateCalls",
         {{"till.ex", "defmodule Till do\n  def @@(n), do: n\nend\n"},
          {"desk.ex", "defmodule Desk do\n  defdelegate @@(n), to: Till\nend\n"},
          {"box.ex", "defmodule Box do\n  def go, do: Desk.@@(1)\nend\n"}}},
        {"ADelegateThatPassesLessThanAll",
         {{"till.ex", "defmodule Till do\n  def @@(n, m \\\\ 1), do: n + m\nend\n"},
          {"desk.ex", "defmodule Desk do\n  defdelegate @@(n), to: Till\nend\n"},
          {"box.ex", "defmodule Box do\n  def go, do: Desk.@@(1)\nend\n"}}},
        {"ADelegateToAnAlias",
         {{"till.ex", "defmodule Shop.Till do\n  def @@(n), do: n\nend\n"},
          {"desk.ex", "defmodule Desk do\n  alias Shop.Till, as: T\n"
                      "  defdelegate @@(n), to: T\nend\n"},
          {"box.ex", "defmodule Box do\n  def go, do: Desk.@@(1)\nend\n"}},
         "Shop.Till.open"},
        {"ADelegateWithAComment",
         {{"till.ex", "defmodule Till do\n  def @@(n), do: n\nend\n"},
          {"desk.ex", "defmodule Desk do\n  defdelegate @@(n), # not to: Box, as: :go\n"
                      "    to: Till\nend\n"},
          {"box.ex", "defmodule Box do\n  def open(n), do: n\nend\n"}}},
        {"ADelegateWithAStringLikeAnOption",
         {{"till.ex", "defmodule Till do\n  def @@(n), do: n\nend\n"},
          {"desk.ex", "defmodule Desk do\n  defdelegate @@(n \\\\ \" as: fake\"), to: Till\n"
                      "end\n"}}},
        {"ADelegateWithANameOfItsOwn",
         {{"till.ex", "defmodule Till do\n  defdelegate @@(n), to: Desk, as: :open\nend\n"},
          {"desk.ex", "defmodule Desk do\n  def open(n), do: n\nend\n"}}},
    };
    return kCases;
}

class EngineMcpElixirClauses : public ulsp::test::McpFixture,
                               public ::testing::WithParamInterface<Renamed> {};

TEST_P(EngineMcpElixirClauses, AreOneFunction) {
    const Renamed& c = GetParam();
    for (const auto& [path, text] : c.files) {
        spit(repo() / path, Renamed::with(text, "open"));
    }
    start();
    const auto done =
        call("rename", R"({"handle":")" + c.handle + R"(","new_name":"start","apply":true})").text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    for (const auto& [path, text] : c.files) {
        EXPECT_EQ(slurp(repo() / path), Renamed::with(text, "start")) << path << "\n" << done;
    }
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpElixirClauses, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

class EngineMcpElixirDoubt : public ulsp::test::McpFixture {
protected:
    /// What renaming `Till.open` answers, which writes nothing.
    std::string refused(const std::string& text, const std::string& handle = "till.ex:Till.open") {
        spit(repo() / "till.ex", text);
        start();
        const auto done =
            call("rename", R"({"handle":")" + handle + R"(","new_name":"start","apply":true})")
                .text;
        EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
        EXPECT_EQ(slurp(repo() / "till.ex"), text);
        return done;
    }
};

// `impl().open(n)` runs whatever answers the callback, which has a name of its own.
TEST_F(EngineMcpElixirDoubt, ACallbackIsNoClause) {
    const auto told = refused("defmodule Till do\n  def open(n), do: impl().open(n)\n"
                              "  defp impl, do: Application.get_env(:till, :impl)\n\n"
                              "  @callback open(integer) :: integer\nend\n");
    EXPECT_NE(told.find("other definitions that may be this symbol's"), std::string::npos) << told;
}

// Each may run `open/2` as well, and was written.
TEST_F(EngineMcpElixirDoubt, ACallThatDoesNotSayHowMany) {
    const auto told =
        refused("defmodule Till do\n  def open(n), do: n\n  def open(n, m), do: n + m\n"
                "end\n\ndefmodule Box do\n  def go(all), do: apply(Till, :open, all)\n"
                "  def far, do: {Till, :open, [1]}\nend\n",
                "Till.open/1");
    EXPECT_NE(told.find("- till.ex:7  "), std::string::npos) << told;
    EXPECT_NE(told.find("- till.ex:8  "), std::string::npos) << told;
}

TEST_F(EngineMcpElixirDoubt, ADelegateToALibrary) {
    const auto told =
        refused("defmodule Till do\n  defdelegate open(path), to: Library.Files\nend\n");
    EXPECT_NE(told.find("Library.Files"), std::string::npos) << told;
}

// Erlang: what an export or a `fun` says of `open/1` has no edge, and is asked about. What it says
// of `open/2`, or a call that passes two, is no question.
TEST_F(EngineMcpElixirDoubt, AnotherArityOfErlangIsNone) {
    const std::string code = "-module(till).\n-export([open/1]).\n-export([open/2, go/0]).\n"
                             "open(N) -> open(N, 1).\nopen(N, 0) -> N;\nopen(N, M) -> N + M.\n"
                             "go() -> till:open(1, 2).\n";
    spit(repo() / "till.erl", code);
    spit(repo() / "box.erl", "-module(box).\n-export([go/0, far/0]).\n"
                             "go() ->\n    till:open(1, 2)\n        + till:open(1).\n"
                             "far() -> lists:map(fun till:open/2, [1]).\n");
    start();
    const auto told =
        call("rename", R"({"handle":"till.erl:open/1","new_name":"start","apply":true})").text;
    EXPECT_TRUE(told.starts_with("status: refused\n")) << told;
    EXPECT_NE(told.find("2 uses are not proven"), std::string::npos) << told;
    EXPECT_NE(told.find("- till.erl:2  "), std::string::npos) << told;
    EXPECT_NE(told.find("- box.erl:5  "), std::string::npos) << told;
    EXPECT_EQ(slurp(repo() / "till.erl"), code);
}

} // namespace
