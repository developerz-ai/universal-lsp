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
        // What is called is a method, whatever stands before it. `new` calls none.
        {"CallBesideAPropertyPhp",
         {{"src/Till.php", "<?php\nclass Till {\n  public $<!kind!> = 1;\n}\n"},
          {"src/use.php", R"(<?php
function a($till) { return $till->kind(); }
function b($till) { return $till-><~kind~>; }
function c($till) { return new $till-><~kind~>(); }
)"}}},
        {"CallBesideAConstantPhp",
         {{"src/Till.php", "<?php\nclass Till {\n  const <!kind!> = 1;\n}\n"},
          {"src/use.php", "<?php\nfunction a($till) { return $till::kind(); }\n"}}},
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
        return __class__.<<kind>>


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
    this.a = new.target.<<kind>>;
  }
}
)"}}},
        // A `new Desk()` reads the one of Desk there, which is renamed with it.
        {"TargetOfNewThatHasItsOwnJavaScript",
         {{"till.js", R"(export class Till {
  static <!kind!> = 1;
  constructor() {
    this.a = new.target.<<kind>>;
  }
}
)"},
          {"desk.js", R"(import { Till } from './till';
export class Desk extends Till {
  static <<kind>> = 2;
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
        // The period that ends a comment is none of the code below it.
        {"BelowACommentPython",
         {{"till.py", R"(class Till:
    def <!open!>(self):
        return 1
)"},
          {"use.py", R"(def use(till):
    # Open it once.
    till.<~open~>()
    # And the
    # other.
    (till
        # The last.
        .<~open~>())
)"}}},
        {"BelowACommentTypeScript",
         {{"till.ts", "export class Till {\n  <!open!>() { return 1; }\n}\n"},
          {"use.ts", R"(export function use(till: any) {
  // Open it once.
  till.<~open~>();
  /* Again. */
  till.<~open~>();
  /** The
   *  last. */ till.<~open~>();
  till
    // Here.
    .<~open~>();
}
)"}}},
        {"BelowACommentGo",
         {{"go.mod", "module shop\n\ngo 1.22\n"},
          {"till.go", R"(package shop

type Till struct{}

func (t Till) <!Open!>() int { return 1 }
)"},
          {"use.go", R"(package shop

import "lib/other"

func use() {
	till := other.Get()
	// Open it once.
	till.<~Open~>()
}
)"}}},
        {"BelowACommentPhp",
         {{"Till.php", "<?php\nclass Till { function <!open!>() { return 1; } }\n"},
          {"use.php", R"(<?php
function useIt($till) {
    // Open it once.
    $till-><~open~>();
    # And Till::
    $till-><~open~>();
}
)"}}},
        {"BelowACommentRust",
         {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", R"(pub mod till;
use till::Till;
pub fn a() {
    let other = lib::get();
    // As of Std::
    other.<~open~>();
    /// See other::
    Till::<<open>>();
}
)"},
          {"src/till.rs", "pub struct Till;\nimpl Till {\n    pub fn <!open!>() {}\n}\n"}}},
        {"BelowACommentLua",
         {{"till.lua", "local Till = {}\nfunction Till.<!open!>() return 1 end\nreturn Till\n"},
          {"use.lua", R"(return function(till)
  -- Open it once.
  till.<~open~>()
  --[[ Again. ]]
  till.<~open~>()
end
)"}}},
        // Nor is one in the string around it.
        {"InsideAStringPhp",
         {{"Till.php", "<?php\nclass Till {\n  public $<!kind!> = 1;\n}\n"}, {"use.php", R"(<?php
function useIt($till, $kind) {
  echo "Kind.$till-><~kind~>";
  echo "Kind.$kind";
}
)"}}},
        // What the comment ends in is no operator: `open` is a key there, and handed out.
        {"KeyBelowACommentJavaScript",
         {{"till.js", R"(function <!open!>() { return 1; }
module.exports = {
  // The old (one)
  <<open>>,
};
)"},
          {"use.js", "const { <<open>> } = require('./till');\n<<open>>();\n"}}},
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
