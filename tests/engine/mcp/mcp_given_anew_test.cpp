// A rename of what a class gives anew: a constant, an attribute, a method in the body of an enum's
// constant. An object has one of them, so the others are renamed with it, or told where the
// language leaves it open which is read.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"ConstantPython",
         {{"shop/files.py", R"(class Files:
    <!RESULT!> = "files"

    def get(self):
        return self.<<RESULT>>


class Yours(Files):
    <<RESULT>> = "yours"
)"},
          {"shop/other.py", R"(from shop.files import Files


class Mine(Files):
    <<RESULT>> = "mine"


class Deep(Mine):
    pass


def f():
    return Mine.<<RESULT>>, Deep.<<RESULT>>


class Box:
    RESULT = "box"


def g(box: Box):
    return box.RESULT
)"}}},
        {"FromTheClassBelowPython", {{"shop/files.py", R"(class Files:
    <<RESULT>> = "files"


class Between(Files):
    pass


class Yours(Between):
    <!RESULT!> = "yours"


class Mine(Files):
    <<RESULT>> = "mine"
)"}}},
        {"AttributeAndMethodPython", {{"shop/files.py", R"(class Files:
    <!result!> = None

    def get(self):
        return self.<<result>>


class Yours(Files):
    def <<result>>(self):
        return "yours"


class Mine(Files):
    def __init__(self):
        self.<<result>> = "mine"
)"}}},
        {"TypeInAClassPython", {{"shop/files.py", R"(class Files:
    class <!Meta!>:
        size = 1

    def get(self):
        return self.<<Meta>>.size


class Yours(Files):
    class <<Meta>>(Files.<<Meta>>):
        size = 2
)"}}},
        {"ConstantAndPropertyPhp", {{"src/Files.php", R"(<?php
class Files {
  const <!RESULT!> = "files";
  protected $RESULT = "f";
  function get() { return self::<<RESULT>>; }
  function kept() { return $this->RESULT; }
}
class Yours extends Files {
  const <<RESULT>> = "yours";
  protected $RESULT = "y";
}
class Other {
  const RESULT = "other";
}
)"}}},
        {"PropertyPhp", {{"src/Files.php", R"(<?php
class Files {
  protected $<!kind!> = "f";
  const kind = 1;
  function kind() { return $this-><<kind>>; }
}
class Yours extends Files {
  protected $<<kind>> = "y";
  const kind = 2;
}
)"}}},
        // `->` reads no constant, and `::` without a `$` no property.
        {"ConstantBesideAStaticPropertyPhp", {{"src/Files.php", R"(<?php
class Files {
  const <!kind!> = "f";
  static $kind = "g";
  function a() { return self::<<kind>>; }
  function b() { return self::$kind; }
  function c($files) { return $files?->kind; }
}
)"}}},
        {"ConstantOfAnInterfacePhp", {{"src/Port.php", R"(<?php
interface Port {
  const <!LIMIT!> = 1;
}
class Till implements Port {
  const <<LIMIT>> = 2;
}
)"}}},
        // Each class has its own private one, and code of the base reads that of the base.
        {"PrivatePropertyPhp", {{"src/Files.php", R"(<?php
class Files {
  private $<!kind!> = "f";
}
class Yours extends Files {
  private $<~kind~> = "y";
}
)"}}},
        // `RESULT` in a method of the base is the base's, `self.class::RESULT` the object's.
        {"ConstantRuby", {{"lib/files.rb", R"(class Files
  <!RESULT!> = "files"
  def get
    <<RESULT>>
  end
end
class Yours < Files
  <~RESULT~> = "yours"
end
class Other
  RESULT = "other"
end
)"}}},
        {"BodyOfAnEnumConstantJava", {{"shop/Kind.java", R"(package shop;
interface Sized { int <<size>>(); }
enum Kind implements Sized {
  RED { public int <<size>>() { return 1; } },
  BLUE {
    public int <<size>>() { return 2; }
    public int <~size~>(int by) { return by; }
  };
  public int <!size!>() { return 0; }
  int twice() { return <<size>>() * 2; }
}
class Box { int size() { return 1; } }
class Uses {
  int go(Kind k, Box b) { return b.size() +
      k.<<size>>(); }
}
)"}}},
        {"FromAnEnumConstantJava", {{"shop/Kind.java", R"(package shop;
enum Kind {
  RED { int <!size!>() { return 1; } },
  BLUE { int <<size>>() { return 2; } };
  abstract int <<size>>();
}
class Uses { int go(Kind k) { return k.<<size>>(); } }
)"}}},
        {"BodyOfAnEnumConstantKotlin", {{"shop/Kind.kt", R"(package shop
enum class Kind {
  RED { override fun <<size>>() = 1 },
  BLUE { override fun <<size>>() = 2 };
  abstract fun <!size!>(): Int
}
fun go(k: Kind) = k.<<size>>()
)"}}},
        // The trait is of this file, though a constant and a type override nothing that is run.
        {"AssociatedTypeRust",
         {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", R"(pub trait Shape {
    type <!Out!>;
    fn make() -> Self::<<Out>>;
}
pub struct Till;
impl Shape for Till {
    type <<Out>> = i32;
    fn make() -> Self::<<Out>> { 3 }
}
)"}}},
        {"AssociatedConstantRust",
         {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", R"(pub trait Shape {
    const <!LIMIT!>: i32;
}
pub struct Till;
impl Shape for Till {
    const <<LIMIT>>: i32 = 3;
}
pub fn go() -> i32 { Till::<<LIMIT>> }
)"}}},
    };
    return kCases;
}

class EngineMcpGivenAnew : public MarkedRenames {};

TEST_P(EngineMcpGivenAnew, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpGivenAnew, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

// A definition that allow_heuristic wrote was renamed and what uses it was not, without a word:
// `y.result` named nothing any more.
class EngineMcpGivenAnewAllowed : public McpFixture {};

TEST_F(EngineMcpGivenAnewAllowed, ADefinitionIsRenamedWithItsUses) {
    spit(repo() / "shop/Files.java", R"(package shop;
class Files { String result = "f"; }
class Yours extends Files { String result = "y"; }
class Uses {
  String mine(Files f) { return f.result; }
  String yours(Yours y) { return y.result; }
}
)");
    start();
    const std::string ask = R"({"handle":"Files.result","new_name":"kept","allow_heuristic":true)";
    const auto done = call("rename", ask + R"(,"apply":true})").text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find("renamed with it and with all their uses, though not proven to be the same "
                        "(1):\n- field "),
              std::string::npos)
        << done;
    EXPECT_EQ(slurp(repo() / "shop/Files.java"), R"(package shop;
class Files { String kept = "f"; }
class Yours extends Files { String kept = "y"; }
class Uses {
  String mine(Files f) { return f.kept; }
  String yours(Yours y) { return y.kept; }
}
)") << done;
}

// Counter-example: what `keep` has is another's, and so is what uses it.
TEST_F(EngineMcpGivenAnewAllowed, ADefinitionThatIsKeptKeepsItsUses) {
    spit(repo() / "shop/Files.java", R"(package shop;
class Files { String result = "f"; }
class Yours extends Files { String result = "y"; }
class Uses {
  String mine(Files f) { return f.result; }
  String yours(Yours y) { return y.result; }
}
)");
    start();
    const auto done =
        call("rename", R"({"handle":"Files.result","new_name":"kept","allow_heuristic":true,)"
                       R"("keep":["shop/Files.java:3"],"apply":true})")
            .text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "shop/Files.java"), R"(package shop;
class Files { String kept = "f"; }
class Yours extends Files { String result = "y"; }
class Uses {
  String mine(Files f) { return f.kept; }
  String yours(Yours y) { return y.result; }
}
)") << done;
}

} // namespace
} // namespace ulsp::test
