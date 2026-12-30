// A rename where what stands before the name says whose it is: a word for the type around it or for
// what that is built on (`parent::kind`), and the code above it, past the comments between them.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        // A property has the name too, and none of these reads it.
        {"ConstantOfTheParentPhp", {{"src/Till.php", R"(<?php
class Till {
  const <!kind!> = 1;
  public $kind = 2;
}
class Desk extends Till {
  function a() { return parent::<~kind~>; }
  function b() { return static::<~kind~>; }
  function c() { return self::<~kind~>; }
}
class Other extends Lib {
  function a() { return parent::kind; }
}
)"}}},
        // `parent` of a class is never that class.
        {"ConstantOfAParentFromOutsidePhp", {{"src/Till.php", R"(<?php
class Till extends Lib {
  const <!kind!> = 1;
  function a() {
    return parent::<~kind~>;
  }
}
)"}}},
        // Whoever takes the trait says what its parent is.
        {"ParentOfATraitPhp",
         {{"src/Till.php", "<?php\nclass Till { function <!open!>() { return 1; } }\n"},
          {"src/Opens.php", R"(<?php
trait Opens {
  function open() {
    return parent::<~open~>();
  }
}
)"}}},
        {"SuperOfAComputedBaseJavaScript",
         {{"till.js", "export class Till {\n  <!open!>() { return 1; }\n}\n"},
          {"desk.js", R"(import { Till } from './till';
import { mix } from 'mixer';
export class Desk extends mix(Till) {
  open() {
    return super.<~open~>();
  }
}
)"}}},
        {"TheClassAroundAMethodPython", {{"till.py", R"(class Till:
    <!kind!> = 1

    def a(self):
        return __class__.<~kind~>


class Desk(Till):
    def b(self):
        return __class__.<~kind~>
)"}}},
        // A word of C# and one of PHP: a variable like any other elsewhere.
        {"VariablesOfThoseNamesPython",
         {{"till.py", R"(class Till:
    def <!open!>(self):
        return 1
)"},
          {"desk.py", R"(class Desk:
    def open(self):
        return 2

    def a(self, base, parent):
        base.<~open~>()
        parent.<~open~>()
)"}}},
        {"TargetOfNewJavaScript", {{"till.js", R"(export class Till {
  static <!kind!> = 1;
  constructor() {
    this.a = new.target.<~kind~>;
  }
}
)"}}},
        // The file is the class, and each function of it a method.
        {"MethodsOfAFileGdscript",
         {{"till.gd", "class_name Till\nfunc <!open!>():\n\treturn 1\n"},
          {"desk.gd", R"(extends Till
func a():
	return self.<~open~>()
func b():
	return super.<~open~>()
func c(till):
	return till.<~open~>()
)"},
          {"gate.gd", R"(func open():
	return 2
func a():
	return self.open()
)"}}},
        {"MethodsOfAPackagePerl",
         {{"Till.pm", "package Till;\nsub <!open!> { return 1; }\n1;\n"},
          {"Desk.pm", R"(package Desk;
use parent "Till";
sub a {
  my $self = shift;
  return $self->SUPER::<~open~>();
}
1;
)"}}},
    };
    return kCases;
}

class EngineMcpBeforeAName : public MarkedRenames {};

TEST_P(EngineMcpBeforeAName, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpBeforeAName, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

} // namespace
} // namespace ulsp::test
