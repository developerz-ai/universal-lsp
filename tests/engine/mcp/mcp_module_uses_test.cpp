// What the answers say of who uses an Elixir module, for each way that code names one. Most write
// less than its whole name, which is all that a search for it finds: `relations` said "none found"
// of a module that four functions call, and named no line where an edge led to one.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <ostream>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

/// The project: a module for each way to name one, and the code that does.
const std::string kStreet = "defmodule Shop.Street do\n"                                   // 1
                            "  alias Shop.Desk.Single\n"                                   // 2
                            "  alias Shop.Desk.{Braces, Struct}\n"                         // 3
                            "  alias Shop.Desk.Renamed, as: Other\n"                       // 4
                            "  alias Shop.Desk\n"                                          // 5
                            "  def a do\n    Single.open(1)\n  end\n"                      // 7
                            "  def b do\n    Braces.open(1)\n  end\n"                      // 10
                            "  def c do\n    Shop.Desk.Full.open(1)\n  end\n"              // 13
                            "  def d do\n    run(Shop.Desk.Value)\n  end\n"                // 16
                            "  def e do\n    Other.open(1)\n  end\n"                       // 19
                            "  def f do\n    %Struct{cash: 1}\n  end\n"                    // 22
                            "  def g do\n    Desk.Partial.open(1)\n  end\n"                // 25
                            "  def h do\n    apply(Desk.Spawn, :open, [1])\n  end\nend\n"; // 28

struct Named {
    std::string module; // of Shop.Desk
    Lines lines;        // of kStreet that name it
    std::string use;    // by which a test runs it, below the same aliases
};

std::ostream& operator<<(std::ostream& out, const Named& named) {
    return out << named.module;
}

const std::vector<Named> kNamed{{"Single", {"2", "7"}, "Single.open(1)"},
                                {"Braces", {"3", "10"}, "Braces.open(1)"},
                                {"Full", {"13"}, "Shop.Desk.Full.open(1)"},
                                {"Value", {"16"}, "run(Shop.Desk.Value)"},
                                {"Renamed", {"4", "19"}, "Other.open(1)"},
                                {"Struct", {"3", "22"}, "%Struct{cash: 1}"},
                                {"Partial", {"25"}, "Desk.Partial.open(1)"},
                                {"Spawn", {"28"}, "apply(Desk.Spawn, :open, [1])"}};

/// The lines of street.ex that `text` tells of: `lib/street.ex:3`, and `at lines 7, 10` behind who
/// uses it. The test's own are among those, and none of them is a line of kNamed.
Lines told(const std::string& text) {
    static const std::regex place(R"(lib/street\.ex:(\d+)|at lines? (\d+(?:, \d+)*))");
    static const std::regex number(R"(\d+)");
    const std::sregex_iterator none;
    Lines out;
    for (std::sregex_iterator at(text.begin(), text.end(), place); at != none; ++at) {
        const auto numbers = at->str((*at)[1].matched ? 1 : 2);
        for (std::sregex_iterator n(numbers.begin(), numbers.end(), number); n != none; ++n) {
            out.insert(n->str());
        }
    }
    return out;
}

class EngineMcpModuleUses : public McpFixture, public testing::WithParamInterface<Named> {
protected:
    void SetUp() override {
        spit(repo() / "mix.exs", "defmodule Shop.MixProject do\n  use Mix.Project\nend\n");
        for (const Named& each : kNamed) {
            spit(repo() / ("lib/" + each.module + ".ex"),
                 "defmodule Shop.Desk." + each.module +
                     " do\n  defstruct [:cash]\n  def open(x), do: x\nend\n");
        }
        spit(repo() / "lib/street.ex", kStreet);
        spit(repo() / "test/street_test.exs",
             "defmodule Shop.StreetTest do\n  use ExUnit.Case\n  alias Shop.Desk.Single\n"
             "  alias Shop.Desk.{Braces, Struct}\n  alias Shop.Desk.Renamed, as: Other\n"
             "  alias Shop.Desk\n\n  test \"opens\" do\n    assert " +
                 GetParam().use + "\n  end\nend\n");
        start();
    }

    std::string asked(const std::string& more) {
        return call("relations",
                    R"({"handle":"Shop.Desk.)" + GetParam().module + R"(")" + more + "}")
            .text;
    }

    /// `text` tells of each line that names the module, and does not say that there is none.
    static void expect_lines(const std::string& text) {
        const auto lines = told(text);
        EXPECT_TRUE(std::ranges::includes(lines, GetParam().lines))
            << testing::PrintToString(lines) << "\n"
            << text;
    }
};

TEST_P(EngineMcpModuleUses, RelationsNamesEachLine) {
    expect_lines(asked(R"(,"direction":"references")"));
    const auto terminal = run({"relations", "Shop.Desk." + GetParam().module});
    EXPECT_EQ(terminal.exit, cli::Exit::ok) << terminal.err;
    expect_lines(terminal.out);
}

// Nobody calls a module, and an answer about its callers counts who else uses it.
TEST_P(EngineMcpModuleUses, ItsCallersAreNoZeroAlone) {
    const auto text = asked("");
    EXPECT_NE(text.find("; 2 other uses ("), std::string::npos) << text;
}

TEST_P(EngineMcpModuleUses, ImpactFindsTheTest) {
    const auto text =
        call("impact", R"({"handles":["Shop.Desk.)" + GetParam().module + R"("],"list":"tests"})")
            .text;
    EXPECT_NE(text.find("test/street_test.exs"), std::string::npos) << text;
}

TEST_P(EngineMcpModuleUses, NothingUsedIsUnreferenced) {
    const auto text = call("map", R"({"mode":"unreferenced"})").text;
    EXPECT_EQ(text.find(" Shop.Desk." + GetParam().module + " ("), std::string::npos) << text;
}

INSTANTIATE_TEST_SUITE_P(Elixir, EngineMcpModuleUses, testing::ValuesIn(kNamed),
                         [](const auto& test) { return test.param.module; });

} // namespace
} // namespace ulsp::test
