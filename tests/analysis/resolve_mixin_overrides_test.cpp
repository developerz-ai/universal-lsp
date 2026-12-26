// A method of a mixin that runs instead of one of the class it is mixed into: neither names the
// other, and the class that has both ties them (resolve/overrides_mixed.cpp).
#include "override_edges.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::edges_of;
using test::Files;
using test::overrides;

const std::string kPhpModel =
    "<?php\nclass Model {\n    public function delete() { $this->perform(); }\n"
    "    protected function perform() {}\n}\n";

TEST(MixinOverrides, TheClassThatHasBothTiesThem) {
    test::expect_overrides({
        {"php",
         {{"a.php", kPhpModel + "trait Soft { protected function perform() {} }\n"
                                "class User extends Model { use Soft; }\n"}},
         "Soft::perform>Model::perform"},
        {"php, over three files, by a name of its own",
         {{"app/Model.php", "<?php\nnamespace App;\nclass Model { function perform() {} }\n"},
          {"lib/Soft.php", "<?php\nnamespace Lib;\ntrait Soft { function perform() {} }\n"},
          {"app/User.php", "<?php\nnamespace App;\nuse Lib\\Soft as Gentle;\n"
                           "class User extends Model { use Gentle; }\n"},
          {"composer.json", R"({"autoload": {"psr-4": {"App\\": "app/", "Lib\\": "lib/"}}})"}},
         "Lib\\Soft::perform>App\\Model::perform"},
        {"php, a trait that uses the trait",
         {{"a.php", kPhpModel + "trait Soft { function perform() {} }\ntrait Softer { use Soft; }\n"
                                "class User extends Model { use Softer; }\n"}},
         "Soft::perform>Model::perform"},
        {"ruby",
         {{"a.rb", "class Base\n  def prepare; end\nend\nmodule Loud\n  def prepare; end\nend\n"
                   "class Exact < Base\n  include Loud\nend\n"}},
         "Loud::prepare>Base::prepare"},
        {"ruby, before the class's own",
         {{"a.rb", "module Loud\n  def prepare; end\nend\n"
                   "class Exact\n  prepend Loud\n  def prepare; end\nend\n"}},
         "Loud::prepare>Exact::prepare"},
    });
}

TEST(MixinOverrides, NothingTiesThem) {
    test::expect_overrides({
        {"no class has the trait",
         {{"a.php", kPhpModel + "trait Soft { function perform() {} }\n"}},
         ""},
        {"the class that has it has no such base",
         {{"a.php",
           kPhpModel + "trait Soft { function perform() {} }\nclass User { use Soft; }\n"}},
         ""},
        {"the class has one of its own",
         {{"a.php", kPhpModel + "trait Soft { function perform() {} }\n"
                                "class User extends Model { use Soft; function perform() {} }\n"}},
         "User::perform>Model::perform User::perform>Soft::perform"},
        {"ruby: a module that extends a class",
         {{"a.rb", "class Base\n  def prepare; end\nend\nmodule Loud\n  def prepare; end\nend\n"
                   "class Exact < Base\n  extend Loud\nend\n"}},
         ""},
    });
}

// The mixin's file is told anew when the class that takes it in changes.
TEST(MixinOverrides, AChangeOfTheClassReachesTheMixin) {
    const std::string user = "<?php\nnamespace App;\nclass User";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"composer.json", R"({"autoload": {"psr-4": {"App\\": "app/"}}})"},
                {"app/Model.php", "<?php\nnamespace App;\nclass Model { function perform() {} }\n"},
                {"app/Soft.php", "<?php\nnamespace App;\ntrait Soft { function perform() {} }\n"},
                {"app/User.php", user + " { use Soft; }\n"}});
    EXPECT_EQ(overrides(test::reference_edges(g)), "");
    test::feed(g, "app/User.php", user + " extends Model { use Soft; }\n");
    g.settle();
    EXPECT_EQ(overrides(test::reference_edges(g)), "App\\Soft::perform>App\\Model::perform");
    test::feed(g, "app/User.php", user + " extends Model {}\n");
    g.settle();
    EXPECT_EQ(overrides(test::reference_edges(g)), "");
}

} // namespace
