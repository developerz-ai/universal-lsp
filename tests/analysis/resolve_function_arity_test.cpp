// Elixir and Erlang: `join/1` and `join/2` are two functions, and a call means the one that takes
// what it passes.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// What each function of `files` calls: `A.go/2` for certain, `A.go/2?` for a guess. A set that
/// the call means one of for certain is one name: the clauses of a function.
std::map<std::string, std::set<std::string>> calls(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto& r = g.resolver();
    std::map<std::string, std::set<std::string>> out;
    const auto name = [&](resolve::FileId file, std::uint32_t def) {
        const auto& facts = r.surface(file);
        const auto told = facts.arguments_of(def);
        return std::string(facts.str(facts.defs.qualified_name[def])) + "/" +
               std::string(told.substr(told.find('-') + 1));
    };
    for (const auto& [path, text] : files) {
        const auto file = r.find(path);
        if (!file) {
            continue;
        }
        for (const auto& e : r.edges(*file)) {
            const auto kind = graph::certain_of(e.kind);
            if (kind != graph::EdgeKind::calls || e.from_def == extract::kNone) {
                continue;
            }
            const bool sure =
                !graph::is_candidate(e.kind) || graph::means_one_of(e.kind, e.provenance);
            out[name(*file, e.from_def)].insert(name(e.to.file, e.to.def) + (sure ? "" : "?"));
        }
    }
    return out;
}

using Called = std::set<std::string>;

/// What `body` calls in a module beside one with a function of one, two and three arguments.
Called called(const std::string& body) {
    return calls(
        {{"a.ex", "defmodule A do\n  def go(0), do: 0\n  def go(x), do: x\n"
                  "  def go(x, y), do: {x, y}\n  def go(x, y, z), do: {x, y, z}\nend\n"},
         {"b.ex", "defmodule B do\n  def run do\n    " + body + "\n  end\nend\n"}})["B.run/0"];
}

TEST(FunctionArity, ACallMeansTheFunctionThatTakesAsMany) {
    for (const auto& [body, wanted] : std::vector<std::pair<std::string, std::string>>{
             {"A.go(1)", "A.go/1"},
             {"A.go 1", "A.go/1"},
             {"A.go(1, 2)", "A.go/2"},
             {"A.go(1, a: 2, b: 3)", "A.go/2"},
             {"A.go(1, [2, 3], %{c: 4})", "A.go/3"},
             {"1 |> A.go()", "A.go/1"},
             {"1 |> A.go", "A.go/1"},
             {"1 |> A.go(2, 3)", "A.go/3"},
             {"[1] |> hd() |> A.go(2)", "A.go/2"},
             {"A.go 1 do\n      2\n    end", "A.go/2"},
             {"&A.go/2", "A.go/2"},
             {"&A.go(&1, 2, 3)", "A.go/3"},
             {"apply(A, :go, [1, 2])", "A.go/2"},
             {"apply(A, :go, [1, b: 2, c: 3])", "A.go/3"},
             {"spawn(A, :go, [1])", "A.go/1"},
         }) {
        EXPECT_EQ(called(body), Called{wanted}) << body;
    }
}

TEST(FunctionArity, WhatItPassesIsNotAlwaysTold) {
    const Called any{"A.go/1?", "A.go/2?", "A.go/3?"};
    for (const std::string body :
         {"apply(A, :go, all)", "{A, :go, [1]}", "Task.async_stream(all, A, :go, [1])",
          "Agent.get(agent, A, :go, [1])", "apply(A, :go, [1 | rest])",
          "quote do: A.go(unquote_splicing(all))", "1 ~> A.go(2)"}) {
        EXPECT_EQ(called(body), any) << body;
    }
    EXPECT_EQ(called("A.go(1, 2, 3, 4)"), any) << "none takes four: it is being written";
}

TEST(FunctionArity, AFunctionOfTheOwnModule) {
    const Files files{{"a.ex", R"(defmodule A do
  def one(x), do: go(x)
  def two(x), do: x |> go(1)
  def by_name(all), do: Enum.map(all, &go/2)
  def itself(x), do: __MODULE__.go(x)
  def piped(x), do: x |> go
  defp go(0), do: 0
  defp go(x), do: x
  defp go(x, y), do: go(x) + y
end
)"}};
    const auto all = calls(files);
    EXPECT_EQ(all.at("A.one/1"), Called{"A.go/1"});
    EXPECT_EQ(all.at("A.two/1"), Called{"A.go/2"});
    EXPECT_EQ(all.at("A.by_name/1"), Called{"A.go/2"});
    EXPECT_EQ(all.at("A.piped/1"), Called{"A.go/1"});
    EXPECT_EQ(all.at("A.go/2"), Called{"A.go/1"});
    EXPECT_FALSE(all.contains("A.itself/1")) << "a private one is called bare";
}

// `def cut(text, by \\ ",")` above its clauses is `cut/1` and `cut/2`, and `cut/1` runs them.
TEST(FunctionArity, ADefaultIsThatOfEveryClause) {
    const Files files{{"a.ex", R"(defmodule A do
  def cut(text, by \\ ",", opts \\ [])
  def cut("", _, _), do: []
  def cut(text, by, opts), do: {text, by, opts}
  def cut(a, b, c, d), do: {a, b, c, d}
  defmacro mac(x, do: block), do: {x, block}
  defmacro mac(x), do: x
end
)"},
                      {"b.ex", R"(defmodule B do
  require A
  def one(x), do: A.cut(x)
  def two(x), do: x |> A.cut(";", trim: true)
  def four(x), do: A.cut(x, 1, 2, 3)
  def none, do: A.cut()
  def mac(x), do: (A.mac x do 1 end)
end
)"}};
    const auto all = calls(files);
    EXPECT_EQ(all.at("B.one/1"), Called{"A.cut/3"});
    EXPECT_EQ(all.at("B.two/1"), Called{"A.cut/3"});
    EXPECT_EQ(all.at("B.four/1"), Called{"A.cut/4"});
    EXPECT_EQ(all.at("B.none/0"), (Called{"A.cut/3?", "A.cut/4?"}));
    EXPECT_EQ(all.at("B.mac/1"), Called{"A.mac/2"});
}

// Of two modules that may be imported only the one that has it is a guess; a function of its own
// that takes another number is one too, for its call may not be written anew yet.
TEST(FunctionArity, ABareCallThatNoFunctionBesideItTakes) {
    const Files files{
        {"a.ex", "defmodule A do\n  def go(x), do: x\n  def run, do: go(1, 2)\nend\n"},
        {"b.ex", "defmodule B do\n  def go(x, y), do: {x, y}\nend\n"},
        {"c.ex", "defmodule C do\n  def go(x, y, z), do: {x, y, z}\nend\n"}};
    EXPECT_EQ(calls(files).at("A.run/0"), (Called{"A.go/1?", "B.go/2?"}));
}

TEST(FunctionArity, AComponentTakesItsAttributesAsOne) {
    const Files files{{"a.ex",
                       "defmodule A do\n  def card(assigns), do: ~H\"\"\"\n  <b/>\n  \"\"\"\n"
                       "  def card(a, b), do: {a, b}\n"
                       "  def page(assigns), do: ~H\"\"\"\n  <.card title=\"a\" />\n  \"\"\"\n"
                       "end\n"}};
    EXPECT_EQ(calls(files).at("A.page/1"), Called{"A.card/1"});
}

// `~m(1 usd)` calls `sigil_m` with the text and the letters behind it.
TEST(FunctionArity, ASigilCallsItsMacro) {
    const Files files{{"sig.ex", "defmodule Sig do\n  defmacro sigil_m(term, _mods), do: term\n"
                                 "  def sigil_m(x), do: x\nend\n"},
                      {"use.ex", "defmodule Use do\n  import Sig\n  def go, do: ~m(hello)\n"
                                 "  def word, do: ~w(a b)a\nend\n"}};
    const auto all = calls(files);
    EXPECT_EQ(all.at("Use.go/0"), Called{"Sig.sigil_m/2?"}) << "as every bare call of an import";
    EXPECT_FALSE(all.contains("Use.word/0")) << "Elixir's own";
}

// `exit({:noproc, {__MODULE__, :call, [x]}})` says what was called, and calls nothing.
TEST(FunctionArity, TheReasonOfAnExitIsNoCall) {
    const Files files{{"a.ex", "defmodule A do\n  def call(x) do\n"
                               "    exit({:noproc, {__MODULE__, :call, [x]}})\n  end\n"
                               "  def run, do: {__MODULE__, :call, [1]}\nend\n"}};
    const auto all = calls(files);
    EXPECT_FALSE(all.contains("A.call/1"));
    EXPECT_EQ(all.at("A.run/0"), Called{"A.call/1"}) << "somebody may run this one";
}

TEST(FunctionArity, Erlang) {
    const Files files{{"a.erl", "-module(a).\n-export([go/1, go/2]).\ngo(0) -> 0;\ngo(X) -> X.\n"
                                "go(X, Y) -> {X, Y}.\none() -> go(1).\ntwo() -> go(1, 2).\n"
                                "three() -> go(1, 2, 3).\nnested() -> go(go(1), 2).\n"},
                      {"b.erl", "-module(b).\n-export([two/0]).\nother() -> a:go(1, 2).\n"}};
    const auto all = calls(files);
    EXPECT_EQ(all.at("one/0"), Called{"go/1"});
    EXPECT_EQ(all.at("two/0"), Called{"go/2"});
    EXPECT_EQ(all.at("three/0"), (Called{"go/1?", "go/2?"}));
    EXPECT_EQ(all.at("nested/0"), (Called{"go/1", "go/2"}));
    EXPECT_EQ(all.at("other/0"), Called{"go/2?"});
}

// C# and Kotlin have a mark in the same byte, from 128 on.
TEST(FunctionArity, AsManyArgumentsAsErlangAllows) {
    const auto of = [](const std::string& one, int many) {
        std::string out = one;
        for (int i = 1; i < many; ++i) {
            out += ", " + one;
        }
        return "(" + out + ")";
    };
    const Files files{{"a.erl", "-module(a).\ngo" + of("_", 126) + " -> 0.\ngo" + of("_", 127) +
                                    " -> 1.\ngo" + of("_", 254) + " -> 2.\nfew() -> go" +
                                    of("1", 126) + ".\nmany() -> go" + of("1", 127) +
                                    ".\nmost() -> go" + of("1", 254) + ".\n"}};
    const auto all = calls(files);
    EXPECT_EQ(all.at("few/0"), Called{"go/126"});
    EXPECT_EQ(all.at("many/0"), Called{"go/127"});
    EXPECT_EQ(all.at("most/0"), Called{"go/254"});
}

} // namespace
