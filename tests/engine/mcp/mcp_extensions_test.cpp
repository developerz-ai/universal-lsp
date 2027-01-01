// A rename and a deletion of a method that a type has from outside: C#'s `this IServices services`,
// Swift's `extension Services`, Scala's `extension (s: Services)`. What the type is, or which types
// are built on it, no file here says where it is a library's.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"OnATypeFromOutsideCSharp",
         {{"Shop/Setup.cs", R"(using Lib;
namespace Shop;
public static class Setup {
  public static IServices <!AddShop!>(this IServices services) => services;
}
)"},
          {"Web/Use.cs", R"(using Lib;
using Shop;
namespace Web;
public class Mine : IServices {
  public void A() { this.<~AddShop~>(); }
}
public class Below : Mine { }
public class Door {
  public void AddShop() { }
}
public class Use {
  public void A(IServices services) { services.<~AddShop~>(); }
  public void B(Services other) { other.<~AddShop~>(); }
  public void C() {
    var made = new Services();
    made.<~AddShop~>();
  }
  public void D(Mine mine) { mine.<~AddShop~>(); }
  public void E(Below below) { below.<~AddShop~>(); }
  public void F(Door door) { door.AddShop(); }
  public void G(IServices services) { Setup.<<AddShop>>(services); }
}
)"}}},
        // No type from outside is built on one of ours.
        {"OnATypeOfOursCSharp",
         {{"Shop/Setup.cs", R"(namespace Shop;
public class Till { }
public static class Setup {
  public static void <!AddShop!>(this Till till) { }
}
)"},
          {"Web/Use.cs", R"(using Lib;
using Shop;
namespace Web;
public class Use {
  public void A(Till till) { till.<<AddShop>>(); }
  public void B(Services other) { other.AddShop(); }
}
)"}}},
        // Whatever fits the parameter.
        {"OnAnyTypeCSharp",
         {{"Shop/Setup.cs", R"(namespace Shop;
public static class Setup {
  public static int <!Count!><T>(this IEnumerable<T> all) => 1;
}
)"},
          {"Web/Use.cs", R"(using Shop;
namespace Web;
public class Use {
  public void A(List<int> all) { all.<~Count~>(); }
}
)"}}},
        {"OnATypeFromOutsideSwift",
         {{"Setup.swift", R"(import Lib
extension Services {
  func <!addShop!>() -> Services { return self }
}
)"},
          {"Use.swift", R"(import Lib
class Mine: Services {
  func a() { self.<~addShop~>() }
}
func b(services: Services) { services.<<addShop>>() }
func c(services: SubServices) { services.<~addShop~>() }
func d(mine: Mine) { mine.<~addShop~>() }
)"}}},
        // Nothing is built on a `String`.
        {"OnAStringSwift",
         {{"Setup.swift", "extension String {\n  func <!cut!>() -> String { return self }\n}\n"},
          {"Use.swift", R"(import Lib
func a(text: String) { text.<<cut>>() }
func b(picture: Picture) { picture.cut() }
)"}}},
        {"OnATypeFromOutsideScala",
         {{"Setup.scala", R"(package shop
import lib.Services
extension (s: Services)
  def <!addShop!>: Services = s
)"},
          {"Use.scala", R"(package web
import lib.Services
import shop.<<addShop>>
class Use {
  def a(services: Services) = {
    services.<~addShop~>
  }
}
)"}}},
    };
    return kCases;
}

class EngineMcpExtensions : public MarkedRenames {};

TEST_P(EngineMcpExtensions, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpExtensions, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

class EngineMcpExtensionDeleted : public McpFixture {};

TEST_F(EngineMcpExtensionDeleted, IsRefusedWhereItMayBeCalled) {
    const std::string setup = "using Lib;\nnamespace Shop;\npublic static class Setup {\n"
                              "  public static void AddShop(this IServices services) { }\n}\n";
    spit(repo() / "Setup.cs", setup);
    spit(repo() / "Use.cs", "using Lib;\nusing Shop;\nclass Use {\n"
                            "  void A(IServices services) { services.AddShop(); }\n}\n");
    start();
    const auto done =
        call("edit_symbol", R"({"op":"delete","handle":"Shop.Setup.AddShop","apply":true})").text;
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find("Use.cs:4"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "Setup.cs"), setup);
}

} // namespace
} // namespace ulsp::test
