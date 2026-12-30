// Elixir functions that a module, a behaviour or a protocol names: who answers for a callback,
// and a rename that follows `&__MODULE__.f/1` and `{Shop, :f, [x]}`.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;

class EngineMcpElixirModules : public ulsp::test::McpFixture {};

TEST_F(EngineMcpElixirModules, WhoAnswersForACallback) {
    spit(repo() / "port.ex", "defmodule Port do\n  @callback step(x :: integer) :: integer\nend\n"
                             "defprotocol Size do\n  def of(x)\nend\n");
    spit(repo() / "fake.ex", "defmodule Fake do\n  @behaviour Port\n  @impl true\n"
                             "  def step(x), do: x\nend\n"
                             "defimpl Size, for: List do\n  def of(x), do: length(x)\nend\n");
    start();
    for (const auto& [asked, answers] :
         {std::pair{"Port.step", "Fake.step"}, std::pair{"Size.of", "Size.List.of"}}) {
        const auto r = call("relations", R"({"handle":")" + std::string(asked) +
                                             R"(","direction":"overrides"})");
        EXPECT_NE(r.text.find(answers), std::string::npos) << r.text;
        const auto rename = call("rename", R"({"handle":")" + std::string(asked) +
                                               R"(","new_name":"other","apply":true})");
        EXPECT_TRUE(rename.text.starts_with("status: applied\n")) << rename.text;
        for (const std::string path : {"port.ex", "fake.ex"}) { // the next is of the same files
            events_->add(repo(), path);
        }
        ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    }
    // A callback and who answers for it are renamed as one.
    EXPECT_EQ(slurp(repo() / "port.ex"),
              "defmodule Port do\n  @callback other(x :: integer) :: integer\nend\n"
              "defprotocol Size do\n  def other(x)\nend\n");
    EXPECT_EQ(slurp(repo() / "fake.ex"),
              "defmodule Fake do\n  @behaviour Port\n  @impl true\n  def other(x), do: x\nend\n"
              "defimpl Size, for: List do\n  def other(x), do: length(x)\nend\n");
}

/// `alias Shop.Desk` and `alias Shop.Desk.{Low, Till}` write no whole name of the module, so
/// nothing was told of it, nor of the tests that run it.
TEST_F(EngineMcpElixirModules, AModuleIsUsedByWhoCallsItsFunctions) {
    spit(repo() / "mix.exs", "defmodule Shop.MixProject do\n  use Mix.Project\nend\n");
    for (const std::string name : {"Till", "Low"}) {
        spit(repo() / "lib" / (name + ".ex"),
             "defmodule Shop.Desk." + name + " do\n  def open(x), do: x\nend\n");
    }
    spit(repo() / "test/braces_test.exs",
         "defmodule BracesTest do\n  use ExUnit.Case\n  alias Shop.Desk.{Low, Till}\n\n"
         "  test \"opens\" do\n    assert Till.open(1)\n  end\nend\n");
    spit(repo() / "test/parent_test.exs",
         "defmodule ParentTest do\n  use ExUnit.Case\n  alias Shop.Desk\n\n"
         "  test \"opens\" do\n    assert Desk.Till.open(1)\n  end\nend\n");
    start();
    const auto uses = call("relations", R"({"handle":"Shop.Desk.Till","direction":"references"})");
    const auto runs = call("impact", R"({"handles":["Shop.Desk.Till"],"list":"tests"})");
    for (const std::string file : {"test/braces_test.exs", "test/parent_test.exs"}) {
        EXPECT_NE(uses.text.find(file), std::string::npos) << uses.text;
        EXPECT_NE(runs.text.find(file), std::string::npos) << runs.text;
    }
}

TEST_F(EngineMcpElixirModules, ARenameFollowsAFunctionNamedByItsModule) {
    const auto text = [](const std::string& f) {
        return "defmodule Tele do\n  def go do\n    attach(&__MODULE__." + f +
               "/1)\n    __MODULE__." + f + "(1)\n    apply(__MODULE__, :" + f +
               ", [1])\n    {Tele, :" + f + ", [2]}\n  end\n  def attach(f), do: f\n  def " + f +
               "(x), do: x\nend\n";
    };
    spit(repo() / "tele.ex", text("fire"));
    start();
    const auto r = call("rename", R"({"handle":"Tele.fire","new_name":"shoot","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "tele.ex"), text("shoot"));
}

// The module that uses the macro calls its own `f`, or this one's: nothing says it.
TEST_F(EngineMcpElixirModules, AMacrosModuleStopsTheRename) {
    spit(repo() / "base.ex", "defmodule Base do\n  defmacro __using__(_) do\n    quote do\n"
                             "      def go, do: __MODULE__.fire(1)\n    end\n  end\n"
                             "  def fire(x), do: x\nend\n");
    start();
    const auto r = call("rename", R"({"handle":"Base.fire","new_name":"shoot","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("base.ex:4"), std::string::npos) << r.text;
}

// `Braces` and `Desk.Braces` name the module by a part of its name, and nothing says what each has
// to be when that changes: the rename wrote the definition alone, and offered to apply it.
TEST_F(EngineMcpElixirModules, AModuleCalledByAPartOfItsNameStopsItsRename) {
    const std::string desk = "defmodule Shop.Desk.Braces do\n  def open(x), do: x\nend\n";
    const std::string street = "defmodule Shop.Street do\n  alias Shop.Desk.{Braces, Till}\n"
                               "  alias Shop.Desk\n  def b, do: Braces.open(1)\n"
                               "  def c, do: Desk.Braces.open(1)\nend\n";
    spit(repo() / "lib/desk.ex", desk);
    spit(repo() / "lib/street.ex", street);
    start();
    const std::string args = R"({"handle":"Shop.Desk.Braces","new_name":"Rail")";
    for (const std::string more : {R"(,"apply":true)", R"(,"apply":true,"allow_heuristic":true)"}) {
        const auto r = call("rename", args + more + "}");
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        for (const std::string line : {"lib/street.ex:2", "lib/street.ex:4", "lib/street.ex:5"}) {
            EXPECT_NE(r.text.find(line), std::string::npos) << line << "\n" << r.text;
        }
        EXPECT_EQ(slurp(repo() / "lib/desk.ex"), desk);
        EXPECT_EQ(slurp(repo() / "lib/street.ex"), street);
    }
    const auto kept = call("rename", args + R"(,"apply":true,"keep":["lib/street.ex"]})");
    EXPECT_TRUE(kept.text.starts_with("status: applied\n")) << kept.text;
    EXPECT_EQ(slurp(repo() / "lib/desk.ex"), "defmodule Rail do\n  def open(x), do: x\nend\n");
    EXPECT_EQ(slurp(repo() / "lib/street.ex"), street);
}

} // namespace
