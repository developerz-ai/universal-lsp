// A rename of an Elixir module, which most of its uses do not name whole: `alias Shop.Desk.Till`
// binds `Till`, for that is what the name ends in. The statement was renamed and what stands on it
// was not, without a word.
#include "../core/looked_at_clock.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Files = std::map<std::string, std::string>;

const std::string kTill = "defmodule Shop.Desk.Till do\n  defstruct [:cash]\n"
                          "  def open(x), do: x\nend\n";

std::string named(std::string text, const std::string& name) {
    for (auto at = text.find('$'); at != std::string::npos; at = text.find('$', at)) {
        text.replace(at, 1, name);
        at += name.size();
    }
    return text;
}

class EngineMcpModuleRename : public McpFixture {
protected:
    LookedAtClock looked_at_;

    void write(const Files& files) {
        spit(repo() / "till.ex", kTill);
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        start();
    }

    std::string rename(const std::string& now, const std::string& more = "",
                       const std::string& handle = "Shop.Desk.Till") {
        return call("rename", R"({"handle":")" + handle + R"(","new_name":")" + now +
                                  R"(","apply":true)" + more + "}")
            .text;
    }

    /// The rename to `now` writes `after` over `before`.
    void expect_written(const std::string& now, const std::string& before,
                        const std::string& after) {
        write({{"use.ex", before}});
        const auto done = rename(now);
        EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
        EXPECT_EQ(slurp(repo() / "use.ex"), after) << done;
        EXPECT_TRUE(slurp(repo() / "till.ex").starts_with("defmodule " + now + " do\n"));
    }

    /// The rename to `now` is refused, names each of `lines`, `path:line  code`, and writes
    /// nothing.
    std::string expect_refused(const std::string& now, const Files& files,
                               const std::vector<std::string>& lines) {
        write(files);
        auto done = rename(now);
        EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
        for (const auto& line : lines) {
            EXPECT_NE(done.find("\n- " + line + "\n"), std::string::npos) << line << "\n" << done;
        }
        for (const auto& [path, text] : files) {
            EXPECT_EQ(slurp(repo() / path), text) << path;
        }
        return done;
    }
};

struct Written {
    std::string test;
    std::string now;
    std::string before;
    std::string after;
};

std::ostream& operator<<(std::ostream& out, const Written& w) {
    return out << w.test;
}

class EngineMcpModuleWritten : public EngineMcpModuleRename,
                               public testing::WithParamInterface<Written> {};

TEST_P(EngineMcpModuleWritten, AsItIsSpelledThere) {
    expect_written(GetParam().now, GetParam().before, GetParam().after);
}

/// Every way to use a module by its short name, in the module that has the alias alone.
std::string uses(const std::string& whole, const std::string& brief) {
    return named("defmodule Use do\n  alias " + whole +
                     "\n\n  @spec go($.t()) :: [$.t()]\n"
                     "  def go(%${cash: 1} = s), do: Enum.map([s], &$.open/1)\n"
                     "  def run(x), do: apply($, :open, [x])\n"
                     "  def all(x), do: [$, {$, x}, %{a: $}] ++ [x |> $.open()]\nend\n\n"
                     "defmodule Other do\n  def go, do: Till.open(1)\nend\n",
                 brief);
}

INSTANTIATE_TEST_SUITE_P(
    Elixir, EngineMcpModuleWritten,
    testing::Values(
        Written{"ByItsAlias", "One", uses("Shop.Desk.Till", "Till"), uses("One", "One")},
        Written{"ByItsAliasInItsPlace", "Shop.Desk.One", uses("Shop.Desk.Till", "Till"),
                uses("Shop.Desk.One", "One")},
        Written{"InTheFunctionThatHasTheAlias", "Shop.Desk.One",
                "defmodule Use do\n  def go(x) do\n    alias Shop.Desk.Till\n    Till.open(x)\n"
                "  end\n\n  def far(x), do: Till.open(x)\nend\n",
                "defmodule Use do\n  def go(x) do\n    alias Shop.Desk.One\n    One.open(x)\n"
                "  end\n\n  def far(x), do: Till.open(x)\nend\n"},
        Written{"ByAnotherNameItStays", "Shop.Desk.One",
                "defmodule Use do\n  alias Shop.Desk.Till, as: Box\n"
                "  def go(%Box{} = b), do: Box.open(b)\nend\n",
                "defmodule Use do\n  alias Shop.Desk.One, as: Box\n"
                "  def go(%Box{} = b), do: Box.open(b)\nend\n"},
        Written{"ByItsOldNameSaidWithAs", "Shop.Desk.One",
                "defmodule Use do\n  alias Shop.Desk.Till, as: Till\n"
                "  def go(b), do: Till.open(b)\nend\n",
                "defmodule Use do\n  alias Shop.Desk.One, as: Till\n"
                "  def go(b), do: Till.open(b)\nend\n"},
        Written{"ByItsOldNameInASpec", "Shop.Desk.One",
                "defmodule Use do\n  alias Shop.Desk.Till, as: Till\n"
                "  @spec go(Till.t()) :: [Till]\n  def go(b), do: [Till, b]\nend\n",
                "defmodule Use do\n  alias Shop.Desk.One, as: Till\n"
                "  @spec go(Till.t()) :: [Till]\n  def go(b), do: [Till, b]\nend\n"},
        Written{
            "InBraces", "Shop.Desk.One",
            "defmodule Use do\n  alias Shop.Desk.{Low, Till}\n  def go, do: Till.open(1)\nend\n",
            "defmodule Use do\n  alias Shop.Desk.{Low, One}\n  def go, do: One.open(1)\nend\n"},
        Written{"BehindItsParent", "Shop.Desk.One",
                "defmodule Use do\n  alias Shop.Desk\n  alias Desk.Till\n"
                "  def go, do: Desk.Till.open(Till.open(1))\nend\n",
                "defmodule Use do\n  alias Shop.Desk\n  alias Desk.One\n"
                "  def go, do: Desk.One.open(One.open(1))\nend\n"},
        Written{"BehindItsOldParent", "One",
                "defmodule Use do\n  alias Shop.Desk, as: D\n  def go, do: D.Till.open(1)\nend\n",
                "defmodule Use do\n  alias Shop.Desk, as: D\n  def go, do: One.open(1)\nend\n"},
        Written{"Whole", "Shop.Desk.One",
                "defmodule Use do\n  def go, do: [Shop.Desk.Till, Shop.Desk.Till.open(1)]\n"
                "  def far, do: Elixir.Shop.Desk.Till.open(1)\nend\n",
                "defmodule Use do\n  def go, do: [Shop.Desk.One, Shop.Desk.One.open(1)]\n"
                "  def far, do: Elixir.Shop.Desk.One.open(1)\nend\n"},
        Written{"FromTheRootOfAllModules", "Shop.Desk.One",
                "defmodule Use do\n  alias Elixir.Shop.Desk.Till\n  def go, do: Till.open(1)\nend\n"
                "defmodule Far do\n  alias Elixir.Shop.Desk.{Low, Till}\n"
                "  def go, do: Till.open(1)\nend\n"
                "defmodule Low do\n  alias Elixir.Shop.Desk\n  def go, do: Desk.Till.open(1)\n"
                "end\n",
                "defmodule Use do\n  alias Elixir.Shop.Desk.One\n  def go, do: One.open(1)\nend\n"
                "defmodule Far do\n  alias Elixir.Shop.Desk.{Low, One}\n"
                "  def go, do: One.open(1)\nend\n"
                "defmodule Low do\n  alias Elixir.Shop.Desk\n  def go, do: Desk.One.open(1)\n"
                "end\n"},
        // Which asks no alias what it means.
        Written{"FromTheRootBesideAnotherOfTheName", "One",
                "defmodule Use do\n  alias Shop.Mall, as: One\n"
                "  def go, do: Elixir.Shop.Desk.Till.open(One.open(1))\nend\n"
                "defmodule Far do\n  alias Shop.Desk.Till\n"
                "  def go, do: Till.open(Elixir.One.Low.open(1))\nend\n",
                "defmodule Use do\n  alias Shop.Mall, as: One\n"
                "  def go, do: Elixir.One.open(One.open(1))\nend\n"
                "defmodule Far do\n  alias One\n"
                "  def go, do: One.open(Elixir.One.Low.open(1))\nend\n"},
        Written{"InAScopeOfARouter", "Shop.Desk.One",
                "defmodule Router do\n  use Phoenix.Router\n\n  scope \"/a\", Shop do\n"
                "    scope \"/b\", Desk do\n      get \"/x\", Till, :open\n"
                "      resources \"/y\", Till\n    end\n  end\nend\n",
                "defmodule Router do\n  use Phoenix.Router\n\n  scope \"/a\", Shop do\n"
                "    scope \"/b\", Desk do\n      get \"/x\", One, :open\n"
                "      resources \"/y\", One\n    end\n  end\nend\n"},
        Written{"InATemplate", "Shop.Desk.One",
                "defmodule Use do\n  alias Shop.Desk.Till\n\n  def go(assigns) do\n"
                "    ~H\"\"\"\n    <Till.open cash={Till.open(1)} />\n    \"\"\"\n  end\nend\n",
                "defmodule Use do\n  alias Shop.Desk.One\n\n  def go(assigns) do\n"
                "    ~H\"\"\"\n    <One.open cash={One.open(1)} />\n    \"\"\"\n  end\nend\n"}),
    [](const auto& test) { return test.param.test; });

TEST_F(EngineMcpModuleRename, IsRefusedWhereNoEditOfTheNameSaysIt) {
    const auto done = expect_refused(
        "One",
        {{"use.ex",
          "defmodule Use do\n  alias Shop.Desk.{Low, Till}\n  def go, do: Till.open(1)\nend\n"}},
        {"use.ex:2  alias Shop.Desk.{Low, Till}"});
    EXPECT_NE(done.find("pass Shop.Desk.One to keep it in Shop.Desk\n"), std::string::npos) << done;
}

/// What a macro brings in with an `alias` of its own is not written in the file.
TEST_F(EngineMcpModuleRename, IsRefusedWhereAMacroHasTheAlias) {
    const Files files{
        {"web.ex", "defmodule Web do\n  defmacro __using__(_) do\n    quote do\n"
                   "      alias Shop.Desk.Till\n      def low, do: Till.open(2)\n    end\n  end\n"
                   "end\n"},
        {"use.ex", "defmodule Use do\n  use Web\n  def go, do: Till.open(1)\nend\n"},
        {"kit.ex", "defmodule EmptyKit do\n  defmacro __using__(_), do: nil\nend\n"},
        {"far.ex", "defmodule Till do\n  def open(x), do: x\nend\n"
                   "defmodule Far do\n  use EmptyKit\n  def go, do: Till.open(1)\nend\n"},
        {"near.ex", "defmodule Near do\n  use GenServer\n  def go, do: Till.open(1)\nend\n"}};
    const auto done = expect_refused(
        "Shop.Desk.One", files,
        {"use.ex:3  def go, do: Till.open(1)", "web.ex:5  def low, do: Till.open(2)"});
    EXPECT_EQ(done.find("far.ex"), std::string::npos) << done;
    EXPECT_EQ(done.find("near.ex"), std::string::npos) << done;
    const auto all = rename("Shop.Desk.One", R"(,"allow_heuristic":true)");
    EXPECT_TRUE(all.starts_with("status: applied\n")) << all;
    EXPECT_EQ(slurp(repo() / "use.ex"),
              "defmodule Use do\n  use Web\n  def go, do: One.open(1)\nend\n");
    EXPECT_EQ(slurp(repo() / "far.ex"), files.at("far.ex"));
}

TEST_F(EngineMcpModuleRename, IsRefusedWhereTheNameMayBeBoundToAnother) {
    const std::string use = "defmodule Use do\n  alias Shop.Desk.Till\n  def go(x) do\n"
                            "    if x do\n      alias Shop.Other.Till\n      Till.open(1)\n"
                            "    else\n      Till.open(2)\n    end\n  end\nend\n";
    const auto done =
        expect_refused("Shop.Desk.One", {{"use.ex", use}}, {"use.ex:8  Till.open(2)"});
    EXPECT_EQ(done.find("use.ex:6"), std::string::npos) << done;
}

/// Of two that one block has the last is meant from there on.
TEST_F(EngineMcpModuleRename, LeavesWhatALaterAliasBinds) {
    expect_written("Shop.Desk.One",
                   "defmodule Use do\n  alias Shop.Desk.Till\n  def go, do: Till.open(1)\n"
                   "  alias Shop.Other.Till\n  def far, do: Till.open(2)\nend\n",
                   "defmodule Use do\n  alias Shop.Desk.One\n  def go, do: One.open(1)\n"
                   "  alias Shop.Other.Till\n  def far, do: Till.open(2)\nend\n");
}

/// `scope "/", Shop do` says what goes before a name where it is Phoenix's.
TEST_F(EngineMcpModuleRename, IsRefusedWhereTheScopeMayBeAnotherMacro) {
    expect_refused("Shop.Desk.One",
                   {{"kit.ex", "defmodule Kit do\n  defmacro scope(_path, _module, do: block), "
                               "do: block\nend\n"},
                    {"web.ex", "defmodule Web do\n  import Kit\n\n  scope \"/\", Shop.Desk do\n"
                               "    get(\"/\", Till, :open)\n  end\nend\n"}},
                   {"web.ex:5  get(\"/\", Till, :open)"});
}

/// The alias would then bind a name that means something else there.
TEST_F(EngineMcpModuleRename, IsRefusedWhereTheNewNameIsTaken) {
    expect_refused("Shop.Desk.One",
                   {{"bound.ex", "defmodule Bound do\n  alias Shop.Other.One\n"
                                 "  alias Shop.Desk.Till\n  def go, do: Till.open(1)\nend\n"},
                    {"used.ex", "defmodule Used do\n  alias Shop.Desk.Till\n"
                                "  def go, do: One.open(1)\nend\n"}},
                   {"bound.ex:4  def go, do: Till.open(1)", "used.ex:3  def go, do: One.open(1)"});
}

/// A module that stands in it has its name before its own; one that is only called so has not.
TEST_F(EngineMcpModuleRename, TakesWhatStandsInItAlong) {
    spit(repo() / "box.ex", "defmodule Shop.Box do\n  defmodule Low do\n    def open(x), do: x\n"
                            "  end\nend\n");
    const std::string far = "defmodule Shop.Box.Far do\n  def open(x), do: x\nend\n";
    spit(repo() / "far.ex", far);
    const std::string use = "defmodule Use do\n  alias Shop.Box\n  alias Shop.$.Low, as: L\n"
                            "  def go, do: Shop.$.Low.open(1)\n  def low, do: $.Low.open(1)\n"
                            "  def far, do: Shop.Box.Far.open(1)\nend\n";
    auto after = named(use, "One");
    after.replace(after.find("alias Shop.Box"), 14, "alias Shop.One");
    spit(repo() / "use.ex", named(use, "Box"));
    start();
    const auto done = rename("Shop.One", "", "Shop.Box");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use.ex"), after) << done;
    EXPECT_EQ(slurp(repo() / "far.ex"), far);
}

/// One with a statement of its own keeps its name, whatever stands in the renamed one by the name
/// before its last.
TEST_F(EngineMcpModuleRename, LeavesAModuleBelowOneThatStandsInIt) {
    spit(repo() / "shop.ex", "defmodule Shop do\n  defmodule Low do\n    def open(x), do: x\n"
                             "  end\nend\n");
    const std::string far = "defmodule Shop.Low.Far do\n  def open(x), do: x\nend\n";
    spit(repo() / "far.ex", far);
    const std::string use = "defmodule Use do\n  alias Shop.Low.Far\n"
                            "  def low, do: $.Low.open(1)\n"
                            "  def far, do: Shop.Low.Far.open(1) + Far.open(1)\nend\n";
    spit(repo() / "use.ex", named(use, "Shop"));
    start();
    const auto done = rename("Store", "", "shop.ex:Shop");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use.ex"), named(use, "Store")) << done;
    EXPECT_EQ(slurp(repo() / "far.ex"), far);
}

TEST_F(EngineMcpModuleRename, IsRefusedWhereAModuleIsNamedThroughOneThatStandsInIt) {
    spit(repo() / "shop.ex", "defmodule Shop do\n  defmodule Low do\n    def open(x), do: x\n"
                             "  end\nend\n");
    spit(repo() / "far.ex", "defmodule Shop.Low.Far do\n  def open(x), do: x\nend\n");
    const std::string use = "defmodule Use do\n  alias Shop.Low\n"
                            "  def far, do: Low.Far.open(1)\nend\n";
    spit(repo() / "use.ex", use);
    start();
    const auto done = rename("Store", "", "shop.ex:Shop");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("\n- use.ex:3  def far, do: Low.Far.open(1)\n"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "use.ex"), use);
}

TEST_F(EngineMcpModuleRename, IsRefusedWhereAnotherModuleIsNamedThroughIt) {
    const std::string own = "defmodule Shop.Box do\n  alias __MODULE__.Far\n"
                            "  def go, do: Far.open(1)\nend\n";
    spit(repo() / "box.ex", own);
    spit(repo() / "far.ex", "defmodule Shop.Box.Far do\n  def open(x), do: x\nend\n");
    const std::string use = "defmodule Use do\n  alias Shop.Box\n"
                            "  def far, do: Box.Far.open(1)\nend\n";
    spit(repo() / "use.ex", use);
    start();
    const auto done = rename("Shop.One", "", "Shop.Box");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("\n- box.ex:2  alias __MODULE__.Far\n"), std::string::npos) << done;
    EXPECT_NE(done.find("\n- use.ex:3  def far, do: Box.Far.open(1)\n"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "use.ex"), use);
    EXPECT_EQ(slurp(repo() / "box.ex"), own);
}

/// A module inside another is called by what its statement says, and whole from anywhere else.
TEST_F(EngineMcpModuleRename, OfAModuleInAnotherKeepsWhatIsAroundIt) {
    const auto text = [](const std::string& name) {
        return named("defmodule Shop.Pay do\n  defmodule $ do\n    def open(x), do: x\n  end\n\n"
                     "  def go, do: $.open(1)\n  def far, do: __MODULE__.$.open(1)\nend\n",
                     name);
    };
    const auto use = [](const std::string& name) {
        return named("defmodule Use do\n  alias Shop.Pay.$\n  alias Shop.Pay.{$}\n"
                     "  def go, do: [$.open(1), Shop.Pay.$.open(1)]\nend\n",
                     name);
    };
    spit(repo() / "pay.ex", text("Slip"));
    spit(repo() / "use.ex", use("Slip"));
    start();
    const auto done = rename("Note", "", "Shop.Pay.Slip");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "pay.ex"), text("Note")) << done;
    EXPECT_EQ(slurp(repo() / "use.ex"), use("Note")) << done;
}

/// A template's aliases are those of the module that has it, which it does not say.
TEST_F(EngineMcpModuleRename, IsRefusedWhereATemplateMayNameIt) {
    expect_refused(
        "Shop.Desk.One",
        {{"page.ex", "defmodule Page do\n  alias Shop.Desk.Till\n  embed_templates \"*\"\nend\n"},
         {"page.html.heex", "<p>{Till.open(1)}</p>\n<Till.open />\n"}},
        {"page.html.heex:1  <p>{Till.open(1)}</p>", "page.html.heex:2  <Till.open />"});
}

class EngineMcpTemplateOfAnother : public EngineMcpModuleRename,
                                   public testing::WithParamInterface<std::string> {};

/// `Till` of a template is the top one, or what its module has by that name.
TEST_P(EngineMcpTemplateOfAnother, IsAskedAbout) {
    const std::string top = "defmodule Till do\n  def open(x), do: x\nend\n";
    write({{"top.ex", top},
           {"use.ex", "defmodule Use do\n  def go, do: Till.open(1)\nend\n"},
           {"page.ex", "defmodule Page do\n  " + GetParam() + "\n  embed_templates \"*\"\nend\n"},
           {"page.html.heex", "<Till.open />\n"}});
    const auto done = rename("One", "", "top.ex:Till");
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("\n- page.html.heex:1  <Till.open />\n"), std::string::npos) << done;
    EXPECT_EQ(done.find("- use.ex"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "top.ex"), top);
}

INSTANTIATE_TEST_SUITE_P(Elixir, EngineMcpTemplateOfAnother,
                         testing::Values("alias Shop.Desk.Till", "alias Shop.Desk, as: Till"),
                         [](const auto& test) { return "Alias" + std::to_string(test.index); });

/// The time may be up when the uses are found and what stands there is not read yet: the rename had
/// the definition and the statement alone then, and offered to write them.
TEST_F(EngineMcpModuleRename, IsWholeWheneverItsTimeIsUp) {
    constexpr std::int64_t time = 60'000;
    tool_clock_ = &looked_at_;
    spit(repo() / "till.ex", kTill);
    spit(repo() / "use.ex", "defmodule Use do\n  alias Shop.Desk.Till\n"
                            "  def go, do: Till.open(1)\nend\n");
    start(true, std::chrono::milliseconds{time});
    const std::string ask = R"({"handle":"Shop.Desk.Till","new_name":"Shop.Desk.One"})";
    call("rename", ask); // what this has judged the next ones know
    const auto from = looked_at_.now();
    call("rename", ask);
    const auto all = (looked_at_.now() - from) / std::chrono::milliseconds{1};
    int whole = 0;
    int cut = 0;
    for (std::int64_t looks = 1; looks <= all + 1; ++looks) {
        looked_at_.step = time / looks + 1;
        const auto answer = call("rename", ask).text;
        if (!answer.starts_with("status: preview\n") ||
            answer.find("apply is refused") != std::string::npos) {
            ++cut;
            continue;
        }
        ++whole;
        ASSERT_NE(answer.find("+  def go, do: One.open(1)\n"), std::string::npos)
            << looks << " of " << all << "\n"
            << answer;
    }
    EXPECT_GT(cut, 0);
    EXPECT_GT(whole, 0);
}

TEST_F(EngineMcpModuleRename, TakesTheNameOfAModuleAlone) {
    write({});
    for (const std::string name : {"one", "Shop.one", "Shop..One", "Shop.One.", ".One", "Shop.1"}) {
        const auto r =
            call("rename", R"({"handle":"Shop.Desk.Till","new_name":")" + name + R"("})");
        EXPECT_TRUE(r.is_error) << name << "\n" << r.text;
    }
    const auto r = call("rename", R"({"handle":"Shop.Desk.Till.open","new_name":"Shop.One"})");
    EXPECT_TRUE(r.is_error) << "of a function: " << r.text;
}

} // namespace
} // namespace ulsp::test
