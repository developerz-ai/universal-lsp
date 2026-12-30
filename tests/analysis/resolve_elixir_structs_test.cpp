// The keys of `defstruct` and `defexception` are fields of their module, and a use is
// certain where a pattern or `%User{}` says whose key it is. Where nothing does, it is a
// candidate: never the function or the attribute of the name.
#include "override_edges.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Lines = std::vector<std::string>;

const std::string kUser = "defmodule Shop.User do\n"
                          "  defstruct [:email, name: \"\", active?: true]\n"
                          "end\n";

/// The edges to fields, but for the containing ones, and not what names the module.
Lines uses(std::map<std::string, std::string> files) {
    files.emplace("user.ex", kUser);
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, files);
    Lines out;
    const auto edges = test::reference_edges(g);
    for (std::size_t at = 0; at < edges.size();) {
        const auto end = edges.find('\n', at);
        const auto line = edges.substr(at, end - at);
        at = end + 1;
        if (!line.ends_with("-> user.ex:Shop.User") &&
            (line.find(" -reads") != std::string::npos ||
             line.find(" -writes") != std::string::npos)) {
            out.push_back(line);
        }
    }
    return out;
}

/// Those of a function `f` of another module, `body` its clause from the head on.
Lines uses_in(const std::string& clause) {
    auto out =
        uses({{"page.ex", "defmodule Page do\n  alias Shop.User\n  def f" + clause + "\nend\n"}});
    for (auto& line : out) {
        const std::string from = "page.ex:Page.f -";
        EXPECT_TRUE(line.starts_with(from)) << line;
        line = line.substr(from.size());
        const auto to = line.find("user.ex:Shop.User.");
        line = to == std::string::npos ? line : line.substr(0, to) + line.substr(to + 18);
    }
    return out;
}

Lines fields(const std::string& text) {
    const auto f = test::extract("elixir", text);
    Lines out;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.defs.kind[d] == extract::DefKind::field) {
            const auto& at = f.defs.name_range[d];
            const auto name = f.str(f.defs.name[d]);
            EXPECT_EQ(text.substr(at.bytes.begin, at.bytes.end - at.bytes.begin), name);
            EXPECT_EQ(at.end_line, at.start_line) << name;
            EXPECT_EQ(at.end_col, at.start_col + name.size()) << name;
            out.emplace_back(f.str(f.defs.qualified_name[d]));
        }
    }
    return out;
}

const std::string kCertainRead = "reads[resolved]-> ";
const std::string kCertainWrite = "writes[resolved]-> ";
const std::string kMayRead = "reads_candidate[heuristic of 1]-> ";
const std::string kMayWrite = "writes_candidate[heuristic of 1]-> ";

TEST(ElixirStructs, EachKeyIsAField) {
    for (const std::string what : {"defstruct", "defexception"}) {
        for (const std::string keys :
             {" a: 1, b?: \"x\"", " [a: 1, b?: \"x\"]", " [:a, :b?]", " [:a, b?: 2]", "([:a, :b?])",
              "(a: 1, b?: 2)", " a: [c: 1],\n    b?: %{d: 1}", " a:\n    1, b?: 2",
              " @keys ++ [:a, b?: 1]", " [:a] ++ [b?: 1]"}) {
            EXPECT_EQ(fields("defmodule M do\n  " + what + keys + "\nend\n"),
                      (Lines{"M.a", "M.b?"}))
                << what << keys;
        }
    }
}

TEST(ElixirStructs, WhatNamesNoKeyIsNone) {
    for (const std::string keys :
         {"defstruct @keys", "defstruct []", "defstruct Map.keys(a: 1)", "defstruct ~w(a b)a",
          "struct(a: 1)", "defstruct", "defstruct [", "defstruct \"a b\": 1"}) {
        EXPECT_EQ(fields("defmodule M do\n  " + keys + "\nend\n"), Lines{}) << keys;
    }
}

TEST(ElixirStructs, AStructWrittenOutSaysWhoseKeyItIs) {
    EXPECT_EQ(uses_in("(n), do: %User{name: n, active?: true}"),
              (Lines{kCertainWrite + "active?", kCertainWrite + "name"}));
    EXPECT_EQ(uses_in("(n), do: %Shop.User{name: n}"), Lines{kCertainWrite + "name"});
    EXPECT_EQ(uses_in("(u), do: %User{u | name: 1}"), Lines{kCertainWrite + "name"});
    EXPECT_EQ(uses_in("(n), do: struct!(User, name: n)"), Lines{kCertainWrite + "name"});
}

TEST(ElixirStructs, InAPatternAKeyIsRead) {
    for (const std::string clause :
         {"(%User{name: n}), do: n", "(%User{name: n}) when n > 1, do: n",
          "({:ok, [%User{name: n}]}), do: n", "(u), do: %User{name: ^u} = get()",
          "(u) do\n case u do\n  %User{name: n} -> n\n end\nend",
          "(us), do: for(%User{name: n} <- us, do: n)",
          "(us), do: Enum.map(us, fn %User{name: n} -> n end)",
          "(u), do: match?(%User{name: 1}, u)"}) {
        EXPECT_EQ(uses_in(clause), Lines{kCertainRead + "name"}) << clause;
    }
    EXPECT_EQ(uses_in("(%User{} = u \\\\ %User{name: 1}), do: u"), Lines{kCertainWrite + "name"})
        << "a default is made, not matched";
}

TEST(ElixirStructs, AVariableHoldsTheStructItIsMatchedWith) {
    for (const std::string clause :
         {"(%User{} = u), do: u.name", "(u = %User{}), do: u.name",
          "(%User{email: 1} = u) when is_map(u), do: u.name",
          "(n) do\n u = %User{email: n}\n u.name\nend", "({:ok, %User{} = u}), do: u.name",
          "(us), do: Enum.map(us, fn %User{} = u -> u.name end)",
          "(x) do\n case x do\n  %User{} = u -> u.name\n end\nend",
          "(x) do\n with {:ok, %User{} = u} <- x do\n  u.name\n end\nend",
          "(us), do: for(%User{} = u <- us, do: u.name)",
          "(%User{} = u) do\n if u do\n  u = nil\n  u\n end\n u.name\nend"}) {
        auto found = uses_in(clause);
        std::erase(found, kCertainRead + "email");
        std::erase(found, kCertainWrite + "email");
        EXPECT_EQ(found, Lines{kCertainRead + "name"}) << clause;
    }
    EXPECT_EQ(uses_in("(%User{} = u), do: %{u | name: 1}"), Lines{kCertainWrite + "name"});
    EXPECT_EQ(uses_in("(%User{} = u), do: struct(u, name: 1)"), Lines{kCertainWrite + "name"});
}

TEST(ElixirStructs, AVariableNothingMatchedMayHoldAny) {
    for (const std::string clause :
         {"(u), do: u.name", "(%User{} = u) do\n u = get(u)\n u.name\nend",
          "(%User{} = u), do: Enum.map(get(u), fn u -> u.name end)",
          "(us), do: Enum.map(us, & &1.name)", "(u), do: u.owner.name", "(u), do: get(u).name",
          "(%mod{} = u), do: u.name", "(u) do\n %User{} = v = u\n u.name\nend"}) {
        EXPECT_EQ(uses_in(clause), Lines{kMayRead + "name"}) << clause;
    }
    EXPECT_EQ(uses_in("(u), do: %{u | name: 1}"), Lines{kMayWrite + "name"});
    EXPECT_EQ(uses_in("(s), do: %{s.user | name: 1}"), Lines{kMayWrite + "name"});
    EXPECT_EQ(uses_in("(m), do: struct(m, name: 1)"), Lines{kMayWrite + "name"});
    EXPECT_EQ(uses_in("(), do: User.name()"), Lines{}) << "a function's call";
    EXPECT_EQ(uses_in("(n), do: %{name: n}"), Lines{}) << "a map's key";
}

// `alias` gives the name its meaning where the pattern stands, not where the key is read.
TEST(ElixirStructs, AnAliasBetweenThePatternAndTheUseLeavesItOpen) {
    EXPECT_EQ(uses_in("(%User{} = u) do\n alias Shop.Other, as: User\n u.name\nend"),
              Lines{kMayRead + "name"});
    EXPECT_EQ(uses_in("(%User{} = u) do\n alias Shop.Other\n u.name\nend"),
              Lines{kCertainRead + "name"});
}

TEST(ElixirStructs, ARescuedExceptionIsOfItsModule) {
    const std::string error = "defmodule Shop.Error do\n  defexception [:message, code: 1]\nend\n";
    for (const std::string clause : {"e in Shop.Error ->", "e in [Shop.Error] ->"}) {
        EXPECT_EQ(uses({{"error.ex", error},
                        {"a.ex", "defmodule A do\n  def f do\n    g()\n  rescue\n    " + clause +
                                     " e.code\n  end\nend\n"}}),
                  Lines{"a.ex:A.f -reads[resolved]-> error.ex:Shop.Error.code"})
            << clause;
    }
    EXPECT_EQ(uses({{"error.ex", error},
                    {"a.ex", "defmodule A do\n  def f do\n    g()\n  rescue\n"
                             "    e in [Shop.Error, B] -> e.code\n  end\nend\n"}}),
              Lines{"a.ex:A.f -reads_candidate[heuristic of 1]-> error.ex:Shop.Error.code"});
}

// `%__MODULE__{}` is the module's own, which in `defimpl` is no module around it.
TEST(ElixirStructs, AModuleNamesItselfInItsOwnKeys) {
    const std::string own = "defmodule Cart do\n"
                            "  @enforce_keys [:id]\n"
                            "  @type t :: %__MODULE__{id: integer(), lines: list()}\n"
                            "  defstruct [:id, lines: []]\n"
                            "  @spec new(integer()) :: t()\n"
                            "  def new(id), do: %__MODULE__{id: id}\n"
                            "  def size(%__MODULE__{} = c), do: length(c.lines)\n"
                            "  defmodule Line do\n"
                            "    defstruct [:id]\n"
                            "    def new(id), do: %__MODULE__{id: id}\n"
                            "  end\n"
                            "  def line(id), do: %__MODULE__.Line{id: id}\n"
                            "end\n";
    EXPECT_EQ(uses({{"cart.ex", own}}),
              (Lines{"cart.ex:Cart -reads[resolved]-> cart.ex:Cart.id",
                     "cart.ex:Cart.Line.new -writes[resolved]-> cart.ex:Cart.Line.id",
                     "cart.ex:Cart.line -writes[resolved]-> cart.ex:Cart.Line.id",
                     "cart.ex:Cart.new -writes[resolved]-> cart.ex:Cart.id",
                     "cart.ex:Cart.size -reads[resolved]-> cart.ex:Cart.lines",
                     "cart.ex:Cart.t -reads[resolved]-> cart.ex:Cart.id",
                     "cart.ex:Cart.t -reads[resolved]-> cart.ex:Cart.lines"}));
    EXPECT_EQ(uses({{"impl.ex", "defmodule Cart do\n  defstruct [:id]\n"
                                "  defimpl Proto, for: Shop.User do\n"
                                "    def run(n), do: %__MODULE__{id: n, name: n}\n  end\nend\n"}}),
              Lines{})
        << "there it is Proto.Shop.User, which has no struct";
}

// `alias __MODULE__.Line` is read where it stands: in Cart, whatever module uses it.
TEST(ElixirStructs, AnAliasOfAModuleInThisOne) {
    for (const std::string alias :
         {"alias __MODULE__.Line", "alias __MODULE__.{Total, Line}", "alias __MODULE__, as: C"}) {
        const std::string of = alias.ends_with("C") ? "C.Line" : "Line";
        EXPECT_EQ(uses({{"cart.ex", "defmodule Cart do\n  " + alias +
                                        "\n  defmodule Page do\n    def f(n), do: %" + of +
                                        "{id: n}\n  end\nend\n"},
                        {"line.ex", "defmodule Cart.Line do\n  defstruct [:id]\nend\n"}}),
                  Lines{"cart.ex:Cart.Page.f -writes[resolved]-> line.ex:Cart.Line.id"})
            << alias;
    }
}

// `name(u)` takes a `%User{}`, and `u.name()` does not call it.
TEST(ElixirStructs, AValueHasNoFunctions) {
    const auto edges = test::edges_of(
        {{"a.ex", "defmodule User do\n  defstruct [:age]\n  def name(u), do: u\nend\n"
                  "defmodule A do\n  def f(%User{} = u), do: u.name()\nend\n"}});
    EXPECT_EQ(edges.find("A.f -calls[resolved]"), std::string::npos) << edges;
}

// A macro's `quote` makes a struct of the module that uses it, and reads that one's.
TEST(ElixirStructs, WhatAMacroQuotesIsOfAnotherModule) {
    const std::string quoted =
        "defmodule Base do\n  defstruct [:id]\n  defmacro __using__(_) do\n    quote do\n"
        "      defstruct [:id, :own]\n      def new, do: %__MODULE__{id: 1}\n"
        "      def old, do: %Base{id: 1, own: 2}\n    end\n  end\nend\n";
    EXPECT_EQ(uses({{"base.ex", quoted}}),
              Lines{"base.ex:Base.__using__.old -writes[resolved]-> base.ex:Base.id"});
}

// A module has a function, an attribute and a type of the key's name: none is the key.
TEST(ElixirStructs, NothingElseOfTheNameIsTheKey) {
    const std::string other = "defmodule Item do\n  @name 1\n  @type name :: integer()\n"
                              "  def name(i), do: i\n  def limit, do: @name\nend\n";
    EXPECT_EQ(
        uses({{"item.ex", other},
              {"a.ex", "defmodule A do\n  def f(%Item{name: n}), do: %Item{name: n}\nend\n"}}),
        Lines{"item.ex:Item.limit -reads[resolved]-> item.ex:Item.name"})
        << "its `defstruct` is not here, and the key is no other module's";
    const std::string both = "defmodule Item do\n  @name 1\n  defstruct name: @name\n"
                             "  def name(%Item{} = i), do: i.name\nend\n";
    EXPECT_EQ(uses({{"item.ex", both}}),
              (Lines{"item.ex:Item.name -reads[resolved]-> item.ex:Item.name",
                     "item.ex:Item.name -reads[resolved]-> item.ex:Item.name"}));
}

} // namespace
