// A rename where the place says of whom the name is by its grammar alone, or by a second definition
// of the same thing: each was left as it was, and nobody told of it.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"AdaptedTraitMethodPhp", {{"src/Till.php", R"(<?php
trait Opens {
  public function <!open!>() { return 1; }
}
trait Shuts {
  public function open() { return 2; }
}
class Till {
  use Opens { <~open~> as start; }
}
class Door {
  use Opens { <~open~> as protected; }
}
class Shop {
  use Shuts { open as start; }
}
)"}}},
        // The variable around it has the name too, and is none of this one's.
        {"InitializerCSharp", {{"Till.cs", R"(namespace Shop {
  public class Till {
    public int <!Level!> { get; set; }
  }
  public class Box {
    public int Level { get; set; }
  }
  public record Row {
    public int Level { get; set; }
  }
  class Uses {
    Till A(int Level) {
      return new Till {
        <~Level~> =
          Level
      };
    }
    Box B(int Level) {
      return new Box { Level = Level };
    }
  }
}
)"}}},
        {"WithCSharp", {{"Row.cs", R"(namespace Shop {
  public record Row {
    public int <!Level!> { get; init; }
  }
  class Uses {
    Row A(Row r, int Level) {
      return r with {
        <~Level~> =
          Level
      };
    }
  }
}
)"}}},
        // `attr_reader` reads the variable of its name, whoever sets it.
        {"VariableOfAReaderRuby", {{"lib/till.rb", R"(class Till
  attr_reader :<!drawer!>
  def initialize(first)
    @<~drawer~> = first
  end
end
class Box
  def initialize(first)
    @drawer = first
  end
end
Till.new(1).<<drawer>>
)"}}},
        // One is built or the other, by the module around it.
        {"ModuleUnderAConditionRust",
         {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", R"(#[cfg(unix)]
mod sys {
    pub fn <!far!>() -> i32 { 1 }
}
#[cfg(not(unix))]
mod sys {
    pub fn <~far~>() -> i32 { 2 }
}
mod other {
    pub fn far() -> i32 { 3 }
}
)"}}},
        {"DeclarationFileBesideTheCode",
         {{"a.d.ts", R"(export function <~unlock~>(n: number): number;
export class Till { shut(): number; }
)"},
          {"a.js", R"(export function <!unlock!>(n) { return n; }
export class Till { shut() { return 1; } }
)"},
          {"b.d.ts", "export function unlock(n: number): number;\n"}}},
        {"MemberInADeclarationFileBesideTheCode",
         {{"a.d.mts", "export class Till { <!shut!>(): number; }\n"},
          {"a.mjs", "export class Till { <~shut~>() { return 1; } }\n"},
          {"b.mjs", "export class Till { shut() { return 1; } }\n"}}},
    };
    return kCases;
}

class EngineMcpUnsaidOwner : public MarkedRenames {};

TEST_P(EngineMcpUnsaidOwner, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpUnsaidOwner, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

class EngineMcpProjection : public McpFixture {};

// `new { Level }` makes a member of that name: renamed as a bare name it broke who reads it.
TEST_F(EngineMcpProjection, KeepsTheMemberOfTheNewObject) {
    spit(repo() / "Till.cs", R"(namespace Shop {
  public class Till {
    public int Level { get; set; }
    public object A() {
      var x = new { Level, Other = Level };
      return x.Level;
    }
    public object B() => new { Level /* cm */ = 3 };
  }
}
)");
    start();
    const auto done =
        call("rename", R"({"handle":"Shop.Till.Level","new_name":"Drawer","allow_heuristic":true,)"
                       R"("keep":["Till.cs:6"],"apply":true})")
            .text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "Till.cs"), R"(namespace Shop {
  public class Till {
    public int Drawer { get; set; }
    public object A() {
      var x = new { Level = Drawer, Other = Drawer };
      return x.Level;
    }
    public object B() => new { Level /* cm */ = 3 };
  }
}
)") << done;
}

// `new { this.Next }` makes one as well, and what it is read of may have the name too.
TEST_F(EngineMcpProjection, KeepsTheMemberThatIsReadThroughSomething) {
    spit(repo() / "Till.cs", R"(namespace Shop {
  public class Till {
    public Till Next;
    public object A() {
      var x = new { this.Next, Other = this.Next };
      return x.Next;
    }
    public object B() => new { Next.Next };
  }
}
)");
    start();
    const auto done =
        call("rename", R"({"handle":"Shop.Till.Next","new_name":"After","allow_heuristic":true,)"
                       R"("keep":["Till.cs:6"],"apply":true})")
            .text;
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "Till.cs"), R"(namespace Shop {
  public class Till {
    public Till After;
    public object A() {
      var x = new { Next = this.After, Other = this.After };
      return x.Next;
    }
    public object B() => new { Next = After.After };
  }
}
)") << done;
}

} // namespace
} // namespace ulsp::test
