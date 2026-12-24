// What a template calls: a file of its own (HEEx, ERB), or one in a string of the program
// (`~H`). Its names follow the rules of the language it is written in (resolve::program_of).
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

const std::string kLayouts =
    "defmodule Shop.Layouts do\n"
    "  def app(assigns) do\n    ~H\"\"\"\n    <main>\n"
    "      <.flash_group flash={@flash} />\n    </main>\n    \"\"\"\n  end\n\n"
    "  def flash_group(assigns), do: ~H\"<div></div>\"\nend\n";

TEST(ResolveTemplates, AComponentOfTheModuleIsCalled) {
    expect(edges({{"lib/layouts.ex", kLayouts}}),
           "lib/layouts.ex:Shop.Layouts.app -calls[resolved]-> "
           "lib/layouts.ex:Shop.Layouts.flash_group");
}

TEST(ResolveTemplates, AComponentOfAnAliasedModuleIsCalled) {
    const auto found =
        edges({{"lib/layouts.ex", kLayouts},
               {"lib/home.ex", "defmodule Shop.Home do\n  alias Shop.Layouts\n\n"
                               "  def home(assigns) do\n    ~H\"\"\"\n    <Layouts.app>\n"
                               "      <p>Hi</p>\n    </Layouts.app>\n    \"\"\"\n  end\nend\n"}});
    expect(found, "lib/home.ex:Shop.Home.home -calls[resolved]-> lib/layouts.ex:Shop.Layouts.app");
}

TEST(ResolveTemplates, AFileOfItsOwnNamesTheModuleWhole) {
    const auto found = edges({{"lib/layouts.ex", kLayouts},
                              {"lib/home.html.heex", "<Shop.Layouts.flash_group flash={@flash} />\n"
                                                     "{Shop.Layouts.app(assigns)}\n"}});
    expect(found, "lib/home.html.heex -calls[resolved]-> lib/layouts.ex:Shop.Layouts.flash_group");
    expect(found, "lib/home.html.heex -calls[resolved]-> lib/layouts.ex:Shop.Layouts.app");
}

// `use ShopWeb, :html` brings the alias, and the import of a `<.card>`: neither is here to see.
TEST(ResolveTemplates, AComponentNothingSaysTheModuleOfIsNotCertain) {
    const auto found =
        edges({{"lib/layouts.ex", kLayouts},
               {"lib/home.html.heex", "<Layouts.flash_group />\n<.flash_group />\n"},
               {"lib/other.ex", "defmodule Shop.Other do\n  def app(x), do: x\n\n"
                                "  def show(assigns), do: ~H\"<.flash_group />\"\nend\n"}});
    EXPECT_EQ(found.find("lib/home.html.heex -calls["), std::string::npos) << found;
    EXPECT_EQ(found.find("Shop.Other.show -calls["), std::string::npos) << found;
}

// A tag is no component, and what an attribute says is no code.
TEST(ResolveTemplates, MarkupCallsNothing) {
    const auto found =
        edges({{"lib/a.ex", "defmodule Shop.A do\n  def main(x), do: x\n"
                            "  def save(x), do: x\n\n  def show(assigns) do\n"
                            "    ~H\"\"\"\n    <main phx-click=\"save\">save</main>\n"
                            "    \"\"\"\n  end\nend\n"}});
    EXPECT_EQ(found, "");
}

// The component's caller is the function, whatever id it is given.
TEST(ResolveTemplates, AComponentWithAnIdIsCalledByTheFunction) {
    expect(
        edges({{"lib/a.ex", "defmodule Shop.A do\n  def field(assigns), do: assigns\n\n"
                            "  def show(assigns) do\n    ~H\"\"\"\n"
                            "    <.field id=\"name\" value={@name} />\n    \"\"\"\n  end\nend\n"}}),
        "lib/a.ex:Shop.A.show -calls[resolved]-> lib/a.ex:Shop.A.field");
}

TEST(ResolveTemplates, AnErbViewCallsAClassItNames) {
    const Files files{{"app/models/invoice.rb",
                       "class Invoice\n  def self.total_all\n  end\n\n  def total\n  end\nend\n"},
                      {"app/views/show.html.erb",
                       "<p id=\"total\"><%= Invoice.total_all %></p>\n<%= invoice.total %>\n"}};
    const auto found = edges(files);
    expect(found, "app/views/show.html.erb -calls[resolved]-> "
                  "app/models/invoice.rb:Invoice::total_all");
    EXPECT_EQ(found.find("app/views/show.html.erb -calls[resolved]-> "
                         "app/models/invoice.rb:Invoice::total\n"),
              std::string::npos)
        << "nothing says what `invoice` is\n"
        << found;
}

// An element's id is no Ruby name.
TEST(ResolveTemplates, AnElementOfAViewIsNothingRubyCalls) {
    const auto found = edges({{"app/models/a.rb", "class A\n  def go\n    total\n  end\nend\n"},
                              {"app/views/a.html.erb", "<p id=\"total\"></p>\n"}});
    EXPECT_EQ(found.find("a.html.erb:total"), std::string::npos) << found;
}

} // namespace
