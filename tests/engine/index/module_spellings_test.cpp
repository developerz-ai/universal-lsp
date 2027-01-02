// What names a module of Elixir by less than its whole name (index/module_spellings.hpp), in files
// as they are now.
#include "index/module_spellings.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace ulsp::test {
namespace {

using How = indexer::ModuleSpelling::How;

class ModuleSpellings : public NameUses {
protected:
    std::map<std::string, How> spelled(const std::string& spec, const std::string& now) const {
        std::map<std::string, How> out;
        for (const auto& each :
             indexer::module_spellings(*snap_, node(spec), now, {.root = repo()})) {
            out.emplace(at(each.use.file, each.use.line), each.how);
        }
        return out;
    }
};

// The index knows of no `alias` in kit.ex, and what that gives to who has `use Kit` is as it is
// now.
TEST_F(ModuleSpellings, AnAliasThatIsSavedSinceGivesItsNameToOtherFiles) {
    load({{"till.ex", "defmodule Shop.Till do\n  def open(x), do: x\nend\n"},
          {"kit.ex", "defmodule Kit do\n  defmacro __using__(_) do\n    quote do\n    end\n"
                     "  end\nend\n"},
          {"use.ex", "defmodule Use do\n  use Kit\n  def go, do: Till.open(1)\nend\n"}});
    EXPECT_EQ(spelled("Shop.Till", "Shop.One"), (std::map<std::string, How>{}));
    spit(repo() / "kit.ex", "defmodule Kit do\n  defmacro __using__(_) do\n    quote do\n"
                            "      alias Shop.Till\n    end\n  end\nend\n");
    EXPECT_EQ(spelled("Shop.Till", "Shop.One"),
              (std::map<std::string, How>{{"kit.ex:4", How::proven}, {"use.ex:3", How::unproven}}));
}

// The macro gives its new name to a file that writes that one for another module, and never the
// old.
TEST_F(ModuleSpellings, AnAliasOfAMacroHidesWhatIsCalledLikeTheNewName) {
    load({{"till.ex", "defmodule Shop.Till do\n  def open(x), do: x\nend\n"},
          {"one.ex", "defmodule One do\n  def open(x), do: x\nend\n"},
          {"kit.ex", "defmodule Kit do\n  defmacro __using__(_) do\n    quote do\n"
                     "      alias Shop.Till\n    end\n  end\nend\n"},
          {"use.ex", "defmodule Use do\n  use Kit\n  def go, do: One.open(1)\nend\n"},
          {"own.ex", "defmodule Own do\n  use Kit\n  alias Web.One\n"
                     "  def go, do: One.open(1)\nend\n"},
          {"far.ex", "defmodule Far do\n  def go, do: One.open(1)\nend\n"}});
    EXPECT_EQ(spelled("Shop.Till", "Shop.One"),
              (std::map<std::string, How>{{"kit.ex:4", How::proven}, {"use.ex:3", How::taken}}));
}

// The new name begins with a word that an alias binds to what the module was in.
TEST_F(ModuleSpellings, AnAliasThatNamesTheFormerPlaceByTheNewOneHidesIt) {
    load({{"till.ex", "defmodule Old.Till do\n  def open(x), do: x\nend\n"},
          {"kit.ex", "defmodule Kit do\n  defmacro __using__(_) do\n    quote do\n"
                     "      alias Old, as: Shop\n    end\n  end\nend\n"},
          {"own.ex", "defmodule Own do\n  alias Old, as: Shop\n"
                     "  def go, do: Shop.Till.open(1)\nend\n"},
          {"use.ex", "defmodule Use do\n  use Kit\n  def go, do: Shop.Till.open(1)\nend\n"}});
    EXPECT_EQ(spelled("Old.Till", "Shop.One"),
              (std::map<std::string, How>{{"own.ex:3", How::taken}, {"use.ex:3", How::taken}}));
    EXPECT_EQ(spelled("Old.Till", "Old.One"),
              (std::map<std::string, How>{{"own.ex:3", How::proven}, {"use.ex:3", How::unproven}}));
}

// The comment says `as:`, and the statement gives no name.
TEST_F(ModuleSpellings, WhatACommentInAnAliasSaysGivesNoName) {
    load({{"till.ex", "defmodule Shop.Till do\n  def open(x), do: x\nend\n"},
          {"desk.ex", "defmodule Shop.Desk do\n  def open(x), do: x\nend\n"},
          {"use.ex", "defmodule Use do\n  alias Shop.{Till, # as: is not needed\n"
                     "              Desk}\n  def go, do: [Till, Desk]\nend\n"},
          {"own.ex", "defmodule Own do\n  alias Shop.Till, # as it was\n    as: Till\n"
                     "  def go, do: [Till]\nend\n"}});
    EXPECT_EQ(spelled("Shop.Till", "Shop.One"),
              (std::map<std::string, How>{{"own.ex:2", How::proven},
                                          {"use.ex:2", How::proven},
                                          {"use.ex:4", How::proven}}));
}

const std::string kOwn = "defmodule Shop.Till do\n  def open(x), do: x\nend\n";

/// `name`, whose `__using__` quotes `code`.
std::string macro(const std::string& name, const std::string& code) {
    return "defmodule " + name + " do\n  defmacro __using__(_) do\n    quote do\n      " + code +
           "\n    end\n  end\nend\n";
}

// An alias that one macro has is nothing to who runs another, and is to who gets there by one.
TEST_F(ModuleSpellings, AnAliasOfAMacroIsOfWhoRunsThatOne) {
    const auto use = [](const std::string& statement) {
        return "defmodule Use do\n  " + statement + "\n  def go, do: Till.open(1)\nend\n";
    };
    load({{"till.ex", kOwn},
          {"top.ex", "defmodule Till do\n  def open(x), do: x\nend\n"},
          {"kit.ex", macro("Kit", "alias Shop.Till")},
          {"empty.ex", macro("EmptyKit", ":ok")},
          {"via.ex", macro("Via", "use Kit")},
          {"use.ex", use("use Kit")},
          {"far.ex", use("use EmptyKit")},
          {"low.ex", use("use Via")},
          {"named.ex", use("require Kit, as: K")}});
    EXPECT_EQ(spelled("Shop.Till", "Shop.One"),
              (std::map<std::string, How>{{"kit.ex:4", How::proven},
                                          {"low.ex:3", How::unproven},
                                          {"named.ex:3", How::unproven},
                                          {"use.ex:3", How::unproven}}));
}

// `get/1` is a function of the module, and no route has the module in another place.
TEST_F(ModuleSpellings, AScopeSaysNothingOfACallThatIsNoRoute) {
    load({{"till.ex", kOwn},
          {"no.ex", "defmodule No do\n  scope \"/\", Shop do\n    get(Till)\n"
                    "    get(\"/a\", Till)\n    forward(\"/b\", Plug, Till)\n"
                    "    match(:get, Till, Plug, :open)\n  end\nend\n"},
          {"yes.ex", "defmodule Yes do\n  scope \"/\", Shop do\n"
                     "    get(\"/a\", Till, :open)\n    forward \"/b\", Till\n"
                     "    match :get, \"/c\", Till, :open\n    resources \"/d\", Till\n"
                     "    live \"/e\", # the till\n      Till\n  end\nend\n"}});
    EXPECT_EQ(spelled("Shop.Till", "Shop.One"),
              (std::map<std::string, How>{{"yes.ex:3", How::proven},
                                          {"yes.ex:4", How::proven},
                                          {"yes.ex:5", How::proven},
                                          {"yes.ex:6", How::proven},
                                          {"yes.ex:8", How::proven}}));
}

// What the scopes of a router put before a name, and what turns that off.
TEST_F(ModuleSpellings, AScopeSaysWhatGoesBeforeAName) {
    load({{"till.ex", kOwn},
          {"off.ex", "defmodule Off do\n  scope \"/\", Shop do\n"
                     "    scope \"/a\", alias: false do\n      get \"/x\", Till, :open\n    end\n"
                     "    scope \"/b\", false do\n      get \"/x\", Till, :open\n    end\n"
                     "    get \"/y\", Till, :open, alias: false\n"
                     "    get \"/z\", Till, :open, as: :till\n  end\nend\n"},
          {"more.ex", "defmodule More do\n  resources \"/a\", Desk, alias: Shop do\n"
                      "    get \"/x\", Till, :open\n  end\n"
                      "  scope \"/b\", Shop do\n    resources \"/c\", Till, alias: Far do\n"
                      "      get \"/x\", Till, :open\n    end\n  end\nend\n"},
          {"value.ex", "defmodule Value do\n  scope \"/\", Shop do\n"
                       "    scope \"/a\", alias: @part do\n      get \"/x\", Till, :open\n"
                       "    end\n  end\nend\n"}});
    EXPECT_EQ(spelled("Shop.Till", "Shop.One"),
              (std::map<std::string, How>{{"more.ex:3", How::proven},
                                          {"more.ex:6", How::proven},
                                          {"off.ex:10", How::proven},
                                          {"value.ex:4", How::unwritten}}));
}

// `scope "/", alias: Desk` is as much below the scope around it as `scope "/", Desk`.
TEST_F(ModuleSpellings, AScopeIsNamedBelowTheOneAroundIt) {
    load({{"desk.ex", "defmodule Shop.Desk do\n  def open(x), do: x\nend\n"},
          {"web.ex", "defmodule Web do\n  scope \"/\", Shop do\n"
                     "    scope \"/a\", alias: Desk do\n    end\n  end\nend\n"}});
    EXPECT_EQ(spelled("Shop.Desk", "Shop.One"),
              (std::map<std::string, How>{{"web.ex:3", How::proven}}));
}

// The last `alias` of a name is meant, but where it may be of another part of the block.
TEST_F(ModuleSpellings, TheLastAliasIsMeant) {
    load({{"till.ex", kOwn},
          {"use.ex", "defmodule Use do\n  alias Shop.Till\n  def go, do: Till.open(1)\n"
                     "  alias Mall.Till\n  def far, do: Till.open(2)\nend\n"},
          {"in.ex", "defmodule In do\n  alias Shop.Till\n  def go(x) do\n"
                    "    alias Mall.Till\n    Till.open(x)\n  end\n"
                    "  def low(x), do: Till.open(x)\nend\n"},
          {"many.ex", "defmodule Many do\n  alias Shop.{Low, Till}\n  alias Mall.{\n"
                      "    Door,\n    Till\n  }\n  def go(x) do\n    if x do\n      1\n"
                      "    else\n      Till.open(x)\n    end\n  rescue\n    _ -> Till\n"
                      "  end\nend\n"},
          {"line.ex", "defmodule Line do\n  def go(x), do: (alias Shop.Till; Till.open(x))\n"
                      "  def far(x), do: Till.open(x)\nend\n"},
          {"part.ex", "defmodule Part do\n  alias Shop.Till\n  def go(x) do\n    if x do\n"
                      "      alias Mall.Till\n      Till.open(1)\n    else\n      Till.open(2)\n"
                      "    end\n  end\nend\n"}});
    EXPECT_EQ(spelled("Shop.Till", "Shop.One"),
              (std::map<std::string, How>{{"in.ex:2", How::proven},
                                          {"in.ex:7", How::proven},
                                          {"line.ex:2", How::proven},
                                          {"line.ex:3", How::unproven},
                                          {"many.ex:2", How::proven},
                                          {"part.ex:2", How::proven},
                                          {"part.ex:8", How::unproven},
                                          {"use.ex:2", How::proven},
                                          {"use.ex:3", How::proven}}));
}

// A module that no `defmodule` says may be one that a macro makes in the renamed one.
TEST_F(ModuleSpellings, AModuleThatAMacroMayMakeInItIsAskedAbout) {
    const std::string kit = "defmodule Kit do\n  defmacro child do\n    quote do\n"
                            "      defmodule Child do\n      end\n    end\n  end\nend\n";
    const std::string far = "defmodule Shop.Far do\n  def open(x), do: x\nend\n";
    const std::string use = "defmodule Use do\n  def go, do: Shop.Child.open(1)\n"
                            "  def far, do: Shop.Far.open(1)\nend\n";
    load({{"kit.ex", kit},
          {"far.ex", far},
          {"use.ex", use},
          {"shop.ex", "defmodule Shop do\n  require Kit\n  Kit.child()\nend\n"}});
    EXPECT_EQ(spelled("shop.ex:Shop", "Store"),
              (std::map<std::string, How>{{"use.ex:2", How::unproven}}));
    load({{"kit.ex", kit},
          {"far.ex", far},
          {"use.ex", use},
          {"shop.ex", "defmodule Shop do\nend\n"}});
    EXPECT_EQ(spelled("shop.ex:Shop", "Store"), (std::map<std::string, How>{}));
    const auto inner = [&](const std::string& before) { // in the module around, or in one beside it
        load({{"kit.ex", kit},
              {"use.ex", "defmodule Use do\n  def go, do: Shop.Desk.Child.open(1)\nend\n"},
              {"shop.ex", before + "  defmodule Desk do\n    Kit.child()\n  end\nend\n"}});
        return spelled("Shop.Desk", "Row");
    };
    EXPECT_EQ(inner("defmodule Shop do\n  require Kit\n"),
              (std::map<std::string, How>{{"use.ex:2", How::unproven}}));
    EXPECT_EQ(inner("defmodule Low do\n  require Kit\nend\n\ndefmodule Shop do\n"),
              (std::map<std::string, How>{}));
}

} // namespace
} // namespace ulsp::test
