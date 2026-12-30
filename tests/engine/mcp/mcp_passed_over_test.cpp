// A rename where a class has several methods of one name, or a record a component beside its
// accessor: what is proven to be the subject is written, and where the resolver only chose among
// several, whichever it chose, the place is told and not left out.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"InheritedOverloadJava",
         {{"a/Till.java", R"(package a;
public class Till {
  public void <!open!>(String s) {}
}
)"},
          {"a/Big.java", R"(package a;
public class Big extends Till {
  public void <~open~>(int n) {}
  void go() { this.<~open~>("x"); }
  void ho() { <~open~>("x"); }
}
)"},
          {"a/Use.java", R"(package a;
class Use {
  void a(Big b) { b.<~open~>("k"); }
  void b(Till t) { t.<<open>>("k"); }
  java.util.function.Consumer<String> c(Big b) { return b::<~open~>; }
}
)"}}},
        {"InheritedOverloadKotlin", {{"a/Till.kt", R"(package a
open class Till {
  fun <!open!>(s: String) {}
}
class Big : Till() {
  fun <~open~>(n: Int) {}
  fun go() { this.<~open~>("x") }
  fun ho() { <~open~>("x") }
}
fun f(b: Big) { b.<~open~>("k") }
fun g(t: Till) { t.<<open>>("k") }
)"}}},
        {"InheritedOverloadSwift", {{"Till.swift", R"(class Till {
  func <!open!>(_ s: String) {}
}
class Big: Till {
  func <~open~>(_ n: Int) {}
  func go() { self.<~open~>("x") }
  func ho() { <~open~>("x") }
  func no() { self.open(1) }
}
func f(b: Big) { b.<~open~>("k") }
)"}}},
        {"OwnOverloadJava",
         {{"a/Till.java", R"(package a;
public class Till {
  public void <~open~>(String s) {}
}
)"},
          {"a/Big.java", R"(package a;
public class Big extends Till {
  public void <!open!>(int n) {}
  void go() { this.<~open~>("x"); }
  void ho() { <~open~>("x"); }
}
)"},
          {"a/Use.java", R"(package a;
class Use {
  void a(Big b) { b.<~open~>("k"); }
  void b(Till t) { t.open("k"); }
  java.util.function.Consumer<String> c(Big b) { return b::<~open~>; }
}
)"}}},
        {"OwnOverloadKotlin", {{"a/Till.kt", R"(package a
open class Till {
  fun <~open~>(s: String) {}
}
class Big : Till() {
  fun <!open!>(n: Int) {}
  fun go() { this.<~open~>("x") }
  fun ho() { <~open~>("x") }
}
fun f(b: Big) { b.<~open~>("k") }
fun g(t: Till) { t.open("k") }
)"}}},
        {"MethodThatIsCalledWithKotlin",
         {{"a/Base.kt", R"(package a
class Till
open class Base {
  fun <!with!>(t: Till, f: () -> Unit) {}
  fun with(n: Int, f: () -> Unit) {}
}
)"},
          {"a/Desk.kt", R"(package a
class Desk : Base() {
  fun go(t: Till) { <~with~>(t) { } }
}
)"}}},
        {"OwnMethodThatOverridesJava",
         {{"a/Till.java", R"(package a;
public class Till {
  public void <<open>>(String s) {}
}
)"},
          {"a/Big.java", R"(package a;
public class Big extends Till {
  public void <!open!>(String s) {}
  void go() { this.<<open>>("x"); }
}
)"}}},
        {"OwnOverloadCpp", {{"a.cpp", R"(struct Till { void <~open~>(const char* s) {} };
struct Big : Till {
  using Till::open;
  void <!open!>(int n) {}
  void run() { this-><~open~>("x"); }
};
)"}}},
        // With the same labels a literal says which is meant, and nothing else does.
        {"OwnOverloadOfTheSameLabelsSwift", {{"Till.swift", R"(class Till {
  func <~open~>(_ s: String) {}
}
class Big: Till {
  func <!open!>(_ n: Int) {}
  func go() { self.open("x") }
  func ho(s: String) { self.<~open~>(s) }
  func no() { self.<~open~>(1) }
}
)"}}},
        // A type that is defined here hides the one of the standard library, and may be made of
        // any.
        {"OwnOverloadOfATypeDefinedHereSwift",
         {{"Till.swift", R"(struct Int: ExpressibleByStringLiteral {
  init(stringLiteral value: String) {}
}
class Till {
  func <~open~>(_ s: String) {}
}
class Big: Till {
  func <!open!>(_ n: Int) {}
  func go() { self.<~open~>("x") }
}
)"}}},
        {"OwnOverloadBesideADefaultSwift", {{"Till.swift", R"(class Till {
  func <~open~>(_ s: String, twice: Bool = false) {}
}
class Big: Till {
  func <!open!>(_ n: Int) {}
  func go(s: String) { self.<~open~>(s) }
  func ho() { self.open("x", twice: true) }
}
)"}}},
        {"OverloadInAnExtensionOfAnotherFileSwift",
         {{"Big.swift", R"(class Big {
  func <!open!>(_ n: Int) {}
  func go(s: String) { self.<~open~>(s) }
  func ho() { self.open("x") }
}
)"},
          {"More.swift", "extension Big {\n  func open(_ s: String) {}\n}\n"}}},
        {"LabelsSwift", {{"Buffer.swift", R"(class Allocator {
  func <!buffer!>(string: String, limit: Int = 1) {}
  func fill() { self.<<buffer>>(string: "x") }
}
extension Allocator {
  func buffer(capacity: Int) {}
  func buffer(_ bytes: Int..., last: Bool) {}
}
func use(a: Allocator) {
  a.<<buffer>>(string: "x")
  a.<<buffer>>(string: "x", limit: 2)
  a.buffer(capacity: 1)
  a.buffer(1, 2, last: true)
}
)"}}},
        {"InheritedLabelsSwift", {{"Till.swift", R"(class Till {
  func <!open!>(with s: String) {}
}
class Big: Till {
  func <~open~>(by n: Int) {}
  func go() { self.<<open>>(with: "x") }
  func ho() { <<open>>(with: "x") }
  func no() { self.open(by: 1) }
}
func f(b: Big, t: Till) {
  b.<<open>>(with: "k")
  b.open(by: 2)
  t.<<open>>(with: "k")
}
)"}}},
        {"LabelsOfAnInheritedSwift", {{"Till.swift", R"(class Till {
  func <~open~>(with s: String) {}
}
class Big: Till {
  func <!open!>(by n: Int, then: () -> Void = {}) {}
  func go() { self.<<open>>(by: 1) }
  func ho() { self.open(with: "x") }
}
func f(b: Big, t: Till) {
  b.<<open>>(by: 2) { print("shut") }
  b.open(with: "k")
  t.open(with: "k")
  _ = Big.<<open>>(b)
}
)"}}},
        {"BaseCSharp", {{"Till.cs", R"(public class Till {
  public void <!Open!>() {}
}
public class Big : Till {
  public void <~Open~>(int n) {}
  public void A() { base.<<Open>>(); }
  public void B() { this.<<Open>>(); }
  public void C() { this.Open(1); }
}
)"}}},
        {"AnotherPartCSharp",
         {{"Till.cs", "public partial class Till { public virtual void <!Open!>() {} }\n"},
          {"Till2.cs", R"(public interface IDoor { void <~Open~>(); }
public partial class Till : IDoor {
  void IDoor.Open() {
    <~Open~>();
    this.<~Open~>();
  }
  public static void Open(string s) {}
}
)"}}},
        {"ComponentOfAnImportedRecordJava",
         {{"a/Shape.java", "package a;\npublic record Shape(int <!size!>) {}\n"},
          {"b/Shape.java", R"(package b;
public class Shape {
  public int size() { return 1; }
}
)"},
          {"c/Use.java", R"(package c;
import a.Shape;
class Use {
  java.util.function.ToIntFunction<Shape> f = Shape::<<size>>;
  int g(Shape s) { return s.<<size>>(); }
  int h(b.Shape s) { return s.size(); }
}
)"}}},
        {"MethodThatAComponentImplementsJava",
         {{"g/Sized.java", "package g;\npublic interface Sized { int <!size!>(); }\n"},
          {"g/Point.java", R"(package g;
public record Point(int <<size>>, int y) implements Sized {
  int two() { return <<size>>() + this.<<size>>(); }
  int raw() { return <<size>> + this.<<size>>; }
}
)"},
          {"g/Use.java", R"(package g;
class Use {
  int a(Sized h) { return h.<<size>>(); }
  int b(Point p) { return p.<<size>>(); }
  java.util.function.ToIntFunction<Point> f = Point::<<size>>;
}
)"}}},
        {"ComponentWithAWrittenAccessorJava",
         {{"g/Sized.java", "package g;\npublic interface Sized { int <<size>>(); }\n"},
          {"g/Point.java", R"(package g;
public record Point(int <!size!>, int y) implements Sized {
  public int <<size>>() { return <<size>>; }
}
)"},
          {"g/Use.java", R"(package g;
class Use {
  int a(Sized h) { return h.<<size>>(); }
  int b(Point p) { return p.<<size>>(); }
}
)"}}},
    };
    return kCases;
}

class EngineMcpPassedOver : public MarkedRenames {};

TEST_P(EngineMcpPassedOver, IsAskedAndTheProvenIsWritten) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpPassedOver, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

} // namespace
} // namespace ulsp::test
