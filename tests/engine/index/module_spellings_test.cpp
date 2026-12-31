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

} // namespace
} // namespace ulsp::test
