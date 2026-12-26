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

} // namespace
