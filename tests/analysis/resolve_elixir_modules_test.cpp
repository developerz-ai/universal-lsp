// Elixir names a function by its module, its name and how many arguments it takes: which one
// `__MODULE__.f(x)` and `{Shop, :f, [x]}` mean, and which a behaviour or a protocol asks for.
#include "override_edges.hpp"

#include <gtest/gtest.h>

#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::overrides;

/// The `calls` edges of `files`, "Tele.attach>Tele.on_stop" each and "?" behind a guess.
std::string calls(const Files& files) {
    std::string out;
    std::istringstream lines(test::edges_of(files));
    const auto name = [](std::string_view end) { return end.substr(end.find(':') + 1); };
    for (std::string line; std::getline(lines, line);) {
        const auto kind = line.find(" -calls");
        const auto arrow = line.find("]-> ");
        if (kind != std::string::npos) {
            out += out.empty() ? "" : " ";
            out += name(std::string_view(line).substr(0, kind));
            out += ">";
            out += name(std::string_view(line).substr(arrow + 4));
            out += line.find("[resolved]") == std::string::npos ? "?" : "";
        }
    }
    return out;
}

/// What `body` calls in `Tele.go`, of a module that `Other` has the functions of too.
std::string called(const std::string& body) {
    return calls({{"tele.ex", "defmodule Tele do\n  def go do\n    " + body +
                                  "\n  end\n  def f(x), do: x\n  defp hidden(x), do: x\nend\n"},
                  {"other.ex", "defmodule Other do\n  def f(x), do: x\n  def hidden(x), do: x\n"
                               "end\ndefmodule Tele.Sub do\n  def f(x), do: x\nend\n"}});
}

TEST(ElixirModuleCalls, AModuleCallsItselfByItsName) {
    for (const std::string body :
         {"__MODULE__.f(1)", "&__MODULE__.f/1", "a(&__MODULE__.f/1, nil)", "1 |> __MODULE__.f()",
          "apply(__MODULE__, :f, [1])", "apply(__MODULE__, :f, args)", "&Tele.f/1",
          "Task.start(__MODULE__, :f, [1])", "{__MODULE__, :f, [1]}", "apply(Tele, :f, [1])",
          "spawn_link(__MODULE__, :f, [1])", "Task.Supervisor.async(s, __MODULE__, :f, [1])",
          ":timer.apply_interval(9, __MODULE__, :f, [1])",
          "Process.spawn(__MODULE__, :f, [1], [:link])"}) {
        EXPECT_EQ(called(body), "Tele.go>Tele.f") << body;
    }
    EXPECT_EQ(called("__MODULE__.Sub.f(1)"), "Tele.go>Tele.Sub.f");
    EXPECT_EQ(called("&__MODULE__.Sub.f/1"), "Tele.go>Tele.Sub.f");
    EXPECT_EQ(called("{Other, :f, [1]}"), "Tele.go>Other.f");
}

// `defp` is called by no module's name; what the module has not is no other module's.
TEST(ElixirModuleCalls, OnlyWhatTheModuleShows) {
    for (const std::string body :
         {"__MODULE__.hidden(1)", "&__MODULE__.hidden/1", "apply(__MODULE__, :none, [1])",
          "{:f, :f, [1]}", "[Tele, :f]", "{Tele, :f}", "GenServer.start_link(__MODULE__, :f, [])",
          "start(__MODULE__, :f, [])", "Process.send(__MODULE__, :f, [])",
          "Process.send(Tele, :f, [:noconnect])"}) {
        EXPECT_EQ(called(body), "") << body;
    }
}

// What a macro quotes is of the module that uses it.
TEST(ElixirModuleCalls, InAMacroTheModuleIsNotKnown) {
    const auto quoted = [](const std::string& body) {
        return calls({{"base.ex", "defmodule Base do\n  defmacro __using__(_) do\n    quote do\n"
                                  "      def go, do: " +
                                      body + "\n    end\n  end\n  def f(x), do: x\nend\n"}});
    };
    EXPECT_EQ(quoted("__MODULE__.f(1)"), "");
    EXPECT_EQ(quoted("{__MODULE__, :f, [1]}"), "");
    EXPECT_EQ(quoted("Base.f(1)"), "Base.__using__.go>Base.f");
}

/// Who calls a function of a module uses the module, by whatever name it has there. A use of it is
/// no use of another whose name ends the same.
TEST(ElixirModuleCalls, AreUsesOfTheModule) {
    const auto used = [](const std::string& directive, const std::string& body) {
        std::string out;
        std::istringstream lines(
            test::edges_of({{"desk.ex", "defmodule Shop.Desk.Till do\n  def open(x), do: x\nend\n"},
                            {"till.ex", "defmodule Till do\n  def open(x), do: x\nend\n"},
                            {"use.ex", "defmodule Use do\n  " + directive + "\n  def go do\n    " +
                                           body + "\n  end\nend\n"}}));
        for (std::string line; std::getline(lines, line);) {
            if (const auto reads = line.find("use.ex:Use.go -reads"); reads != std::string::npos) {
                out += line.substr(line.find('[')) + "\n";
            }
        }
        return out;
    };
    const std::string its = "[resolved]-> desk.ex:Shop.Desk.Till\n";
    for (const auto& [directive, body] : std::vector<std::pair<std::string, std::string>>{
             {"alias Shop.Desk.Till", "Till.open(1)"},
             {"alias Shop.Desk.{Low, Till}", "Till.open(1)"},
             {"alias Shop.Desk.Till, as: Other", "Other.open(1)"},
             {"alias Shop.Desk", "Desk.Till.open(1)"},
             {"alias Elixir.Shop.Desk.Till", "Till.open(1)"},
             {"alias Elixir.Shop.Desk.{Low, Till}", "Till.open(1)"},
             {"alias Other, as: Shop", "Elixir.Shop.Desk.Till.open(1)"},
             {"alias Shop.Desk", "1 |> Desk.Till.open()"},
             {"alias Shop.Desk", "Enum.map([1], &Desk.Till.open/1)"},
             {"@doc false", "Shop.Desk.Till.open(1)"},
             {"require Shop.Desk.Till", "Shop.Desk.Till.none(1)"}, // a macro may have made it
         }) {
        EXPECT_EQ(used(directive, body), its) << directive << "; " << body;
    }
    EXPECT_EQ(used("@doc false", "Till.open(1)"), "[resolved]-> till.ex:Till\n");
    EXPECT_EQ(used("@doc false", "Desk.Till.open(1)"), "") << "no alias says which";
}

TEST(ElixirOverrides, WhatABehaviourAsksFor) {
    const std::string port = "defmodule Port do\n  @callback step(x :: integer) :: integer\n"
                             "  @callback stop() :: :ok when x: term()\n"
                             "  def other(x), do: x\nend\n";
    const auto fake = [&](const std::string& body) {
        return Files{{"port.ex", port}, {"fake.ex", "defmodule Fake do\n" + body + "end\n"}};
    };
    test::expect_overrides({
        {"with @impl", fake("  @behaviour Port\n  @impl true\n  def step(x), do: x\n"),
         "Fake.step>Port.step"},
        {"without", fake("  @behaviour Port\n  def step(x), do: x\n  def stop, do: :ok\n"),
         "Fake.step>Port.step Fake.stop>Port.stop"},
        {"with a guard", fake("  @behaviour Port\n  def step(x) when x > 0, do: x\n"),
         "Fake.step>Port.step"},
        {"each clause", fake("  @behaviour Port\n  def step(0), do: 0\n  def step(x), do: x\n"),
         "Fake.step>Port.step Fake.step>Port.step"},
        {"a default", fake("  @behaviour Port\n  def step(x, by \\\\ 1), do: x + by\n"),
         "Fake.step>Port.step"},
        {"other arguments", fake("  @behaviour Port\n  def step(x, y), do: x + y\n"), ""},
        {"private", fake("  @behaviour Port\n  defp step(x), do: x\n"), ""},
        {"no callback", fake("  @behaviour Port\n  def other(x), do: x\n"), ""},
        {"no behaviour", fake("  alias Port\n  def step(x), do: x\n"), ""},
        {"of a module inside",
         fake("  @behaviour Port\n  defmodule In do\n    def step(x), do: x\n  end\n"), ""},
        {"used, which may say @behaviour", fake("  use Port\n  def step(x), do: x\n"),
         "Fake.step>Port.step?"},
        {"used around it", fake("  use Port\n  defmodule In do\n    def step(x), do: x\n  end\n"),
         ""},
    });
}

TEST(ElixirOverrides, WhatAProtocolAsksFor) {
    const std::string size =
        "defprotocol Shop.Size do\n  def of(x)\n  def of(x, unit)\n  def name(x)\nend\n";
    const auto by = [&](const std::string& text) {
        return Files{{"size.ex", size}, {"a.ex", text}};
    };
    test::expect_overrides({
        {"for a type", by("defimpl Shop.Size, for: List do\n  def of(x), do: length(x)\nend\n"),
         "Shop.Size.List.of>Shop.Size.of"},
        {"for several", by("defimpl Shop.Size, for: [List, Map] do\n  def name(_), do: :n\nend\n"),
         "Shop.Size.List.name>Shop.Size.name Shop.Size.Map.name>Shop.Size.name"},
        {"on a line of its own",
         by("defimpl Shop.Size,\n  for:\n    List do\n  def of(x), do: length(x)\nend\n"),
         "Shop.Size.List.of>Shop.Size.of"},
        {"each of several there",
         by("defimpl Shop.Size,\n  for:\n    [List] do\n  def name(_), do: :n\nend\n"),
         "Shop.Size.List.name>Shop.Size.name"},
        {"in the type's module, by an alias",
         by("defmodule Box do\n  alias Shop.Size\n  defimpl Size do\n"
            "    def name(_), do: :box\n    def help(x), do: x\n    defp of(x), do: x\n"
            "  end\nend\n"),
         "Size.Box.name>Shop.Size.name"},
        {"in the type's module, on one line",
         by("defmodule Box do\n  defimpl Shop.Size, do: (def name(_), do: :box)\nend\n"),
         "Box.name>Shop.Size.name"},
        {"another type's, on one line",
         by("defmodule Box do\n  defimpl Shop.Size, for: List, do: def(name(_), do: 1)\nend\n"),
         ""},
        {"another protocol's",
         by("defprotocol Size do\n  def none(x)\nend\n"
            "defimpl Size, for: List do\n  def of(x), do: x\nend\n"),
         ""},
        {"no protocol", by("defimpl Other, for: List do\n  def of(x), do: x\nend\n"), ""},
    });
}

} // namespace
