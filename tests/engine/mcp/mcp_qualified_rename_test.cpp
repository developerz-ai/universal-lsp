// A type used by its full name alone: a rename changes every place, or says which it does not
// know and writes nothing. It once found no use, renamed the definition and broke the rest.
#include "engine/core/error.hpp"
#include "engine/edit/text_edit.hpp"
#include "mcp/tools/rename_sites.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;

struct QualifiedRename {
    std::string test;
    std::vector<std::pair<std::string, std::string>> files; // `Till` in them is the type
    bool proven;                                            // by edges, else the rename is refused
};

void PrintTo(const QualifiedRename& c, std::ostream* out) {
    *out << c.test;
}

const std::vector<QualifiedRename>& qualified_renames() {
    static const std::vector<QualifiedRename> kCases{
        // `ns ::Till` is a path and `const ::Till` is none: what stands before the sign tells.
        {"CppFromTheGlobalNamespaceBehindAWord",
         {{"till.h", "#pragma once\nstruct Till { int id; };\n"},
          {"use.cpp", "#include \"till.h\"\n#include <vector>\n"
                      "typedef ::Till A;\ntypedef const ::Till B;\ntypedef ::Till *C;\n"
                      "typedef ::Till (*D)(const ::Till &);\ntypedef std::vector<::Till> E;\n"
                      "using ::Till;\nextern ::Till one;\nstatic\n    ::Till two;\n"
                      "const ::Till &get(const ::Till &a);\n"
                      "struct S : public ::Till { friend struct ::Till; };\n"
                      "int f(void *m) {\n  try { } catch (const ::Till &e) { return e.id; }\n"
                      "  return sizeof(::Till) + (new ::Till())->id;\n}\n"}},
         true},
        {"RustFromTheRootBehindAWord",
         {{"src/lib.rs", "pub trait Till {}\n"},
          {"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},

          {"src/main.rs", "struct Desk;\nimpl ::shop::Till for Desk {}\n"
                          "fn run(t: &dyn ::shop::Till) -> Box<dyn ::shop::Till> {\n"
                          "    Box::new(Desk)\n}\nfn main() {}\n"}},
         true},
        {"RubyFromTheRootBehindAWord",
         {{"till.rb", "class Till\nend\n"},
          {"desk.rb", "class Desk < ::Till\n  def run\n    return ::Till if ::Till\n"
                      "    raise ::Till unless is_a? ::Till\n  end\nend\n"}},
         true},
        {"Java",
         {{"shop/Till.java", "package shop;\npublic class Till {\n"
                             "  public static int make() { return 1; }\n"
                             "  public static class Slip {}\n}\n"},
          {"desk/Ext.java", "package desk;\nclass Ext extends shop.Till {}\n"},
          {"desk/Use.java", "package desk;\nclass Use {\n  shop.Till field;\n"
                            "  Object b() { return new shop.Till(); }\n"
                            "  int c() { return shop.Till.make(); }\n"
                            "  boolean d(Object o) { return o instanceof shop.Till; }\n"
                            "  java.util.List<shop.Till> e() { return null; }\n"
                            "  Object h() { return shop.Till.class; }\n"
                            "  java.util.function.Supplier<Object> j() { return shop.Till::new; }\n"
                            "  shop.Till.Slip k;\n}\n"}},
         true},
        {"JavaAnnotation",
         {{"shop/Till.java", "package shop;\npublic @interface Till {}\n"},
          {"desk/Use.java", "package desk;\n@shop.Till\nclass Use {\n  @shop.Till() int a;\n}\n"}},
         true},
        {"Kotlin",
         {{"shop/Till.kt", "package shop\nopen class Till\n"},
          {"desk/Use.kt", "package desk\nclass Ext : shop.Till()\nclass Use {\n"
                          "  val f: shop.Till? = null\n  fun a(): Any { return shop.Till() }\n"
                          "  fun b(o: Any): Boolean { return o is shop.Till }\n"
                          "  fun c(): List<shop.Till>? { return null }\n"
                          "  fun g(): Any { return shop.Till::class }\n}\n"}},
         true},
        {"KotlinAnnotation",
         {{"shop/Till.kt", "package shop\nannotation class Till\n"},
          {"desk/Use.kt", "package desk\n@shop.Till\nclass Use {\n  @shop.Till() val a = 1\n}\n"}},
         true},
        {"Dart",
         {{"lib/till.dart", "class Till {}\n"},
          {"lib/use.dart", "import 'till.dart' as shop;\nclass Ext extends shop.Till {}\n"
                           "shop.Till? a;\n"}},
         false}};
    return kCases;
}

std::string renamed(std::string text) {
    for (auto at = text.find("Till"); at != std::string::npos; at = text.find("Till", at)) {
        text.replace(at, 4, "Drawer");
    }
    return text;
}

class EngineMcpQualifiedRename : public ulsp::test::McpFixture,
                                 public testing::WithParamInterface<QualifiedRename> {
protected:
    void SetUp() override {
        for (const auto& [path, text] : GetParam().files) {
            spit(repo() / path, text);
        }
        start();
    }
};

TEST_P(EngineMcpQualifiedRename, ChangesAllOrNothing) {
    const auto& files = GetParam().files;
    const auto r = call("rename", R"({"handle":")" + files.front().first +
                                      R"(:Till","new_name":"Drawer","apply":true})");
    const bool applied = r.text.starts_with("status: applied\n");
    EXPECT_EQ(applied, GetParam().proven) << r.text;
    for (const auto& [path, text] : files) {
        // A public class of Java is found in the file of its name alone.
        const auto now = applied && path.ends_with(".java") ? renamed(path) : path;
        ASSERT_TRUE(ulsp::test::fs::exists(repo() / now)) << now << '\n' << r.text;
        EXPECT_EQ(slurp(repo() / now), applied ? renamed(text) : text) << path << '\n' << r.text;
    }
}

INSTANTIATE_TEST_SUITE_P(Languages, EngineMcpQualifiedRename,
                         testing::ValuesIn(qualified_renames()),
                         [](const auto& test) { return test.param.test; });

/// A property that a file of another language uses by its getter: renamed alone, that file
/// names what is no more.
class EngineMcpAccessorRename : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "shop/Cart.kt", kCart);
        spit(repo() / "shop/Use.java", kUse);
        spit(repo() / "shop/Named.kt",
             "package shop\n@JvmName(\"other\")\nfun top(): Int { return 1 }\n");
        spit(repo() / "shop/By.java", "package shop;\nclass By {\n"
                                      "  int a() { return NamedKt.other(); }\n}\n");
        start();
    }

    static constexpr auto kCart = "package shop\nclass Cart(val size: Int) {\n"
                                  "  fun twice(): Int { return size + size }\n"
                                  "  val gone: Int = 1\n}\n";
    static constexpr auto kUse = "package shop;\nclass Use {\n"
                                 "  int a(Cart c) { return c.getSize(); }\n"
                                 "  int b(Cart c) { return c.getGone(); }\n}\n";
};

TEST_F(EngineMcpAccessorRename, IsRefusedUntilTheAccessorsAreKept) {
    const std::string args = R"("handle":"shop/Cart.kt:Cart.size","new_name":"count")";
    const auto preview = call("rename", "{" + args + "}");
    EXPECT_TRUE(preview.text.starts_with("status: preview\n")) << preview.text;
    EXPECT_NE(preview.text.find("1 use names it by an accessor of another language"),
              std::string::npos)
        << preview.text;
    EXPECT_NE(preview.text.find("shop/Use.java:3"), std::string::npos) << preview.text;

    // Not even allow_heuristic: that says a guess is right, and this is none.
    for (const std::string more : {"", R"(,"allow_heuristic":true)"}) {
        const auto r = call("rename", "{" + args + R"(,"apply":true)" + more + "}");
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_EQ(slurp(repo() / "shop/Cart.kt"), kCart) << r.text;
    }
    const auto r = call("rename", "{" + args + R"(,"apply":true,"keep":["shop/Use.java:3"]})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "shop/Cart.kt"), "package shop\nclass Cart(val count: Int) {\n"
                                              "  fun twice(): Int { return count + count }\n"
                                              "  val gone: Int = 1\n}\n");
    EXPECT_EQ(slurp(repo() / "shop/Use.java"), kUse);
}

/// What overrides it is renamed with it, so an accessor of that one is named wrongly too.
TEST_F(EngineMcpAccessorRename, OfOneThatOverridesItStopsItAsWell) {
    write_file("shop/Basket.kt",
               "package shop\nopen class Basket {\n"
               "  open fun getWeight(): Int = 1\n}\n"
               "class Bag : Basket() {\n  override fun getWeight(): Int = 2\n}\n");
    write_file("shop/Load.java", "package shop;\nclass Load extends Basket {\n"
                                 "  @Override int getWeight() { return 3; }\n}\n");
    write_file("shop/Weigh.kt", "package shop\nfun weigh(l: Load): Int { return l.weight }\n");
    const auto r =
        call("rename", R"({"handle":"shop/Basket.kt:Basket.getWeight","new_name":"getMass"})");
    EXPECT_NE(r.text.find("by an accessor of another language"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("shop/Weigh.kt:2"), std::string::npos) << r.text;
}

/// Java's getter overrides Kotlin's property, and is no `size` of its own: it was renamed with it,
/// and `getSize` became `countize`.
TEST_F(EngineMcpAccessorRename, AGetterThatOverridesThePropertyIsToldAndNotWritten) {
    const std::string kay = "package shop\ninterface Kay {\n  val size: Int\n}\n"
                            "class Own : Kay {\n  override val size: Int = 2\n}\n";
    const std::string tin = "package shop;\nclass Tin implements Kay {\n"
                            "  @Override public int getSize() { return 1; }\n"
                            "  int twice() { return getSize() + getSize(); }\n}\n";
    write_file("shop/Kay.kt", kay);
    write_file("shop/Tin.java", tin);
    const auto back = call(
        "rename", R"({"handle":"shop/Tin.java:Tin.getSize",)"
                  R"("new_name":"getCount","apply":true,"keep":["shop/Kay.kt","shop/Use.java"]})");
    EXPECT_TRUE(back.text.starts_with("status: applied\n")) << back.text;
    EXPECT_EQ(slurp(repo() / "shop/Kay.kt"), kay) << "nor the other way round";
    write_file("shop/Tin.java", tin);

    const std::string args = R"({"handle":"shop/Kay.kt:Kay.size","new_name":"count","apply":true)";
    const auto told = call("rename", args + "}");
    EXPECT_TRUE(told.text.starts_with("status: refused\n")) << told.text;
    EXPECT_NE(told.text.find("shop/Tin.java:3"), std::string::npos) << told.text;

    const auto r = call("rename", args + R"(,"keep":["shop/Tin.java"]})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "shop/Tin.java"), tin);
    EXPECT_EQ(slurp(repo() / "shop/Kay.kt"),
              "package shop\ninterface Kay {\n  val count: Int\n}\n"
              "class Own : Kay {\n  override val count: Int = 2\n}\n");
}

/// Whatever says that a place is the symbol's, no word but its name is written over.
TEST(RenameSites, OnlyTheNameIsWrittenOver) {
    const std::string text = "int getSize();\nint size;\n";
    const auto edit = ulsp::mcp::detail::name_edit("a.java", text, 19, "size", "count");
    EXPECT_EQ(ulsp::edit::apply_edits(text, {edit}), "int getSize();\nint count;\n");
    EXPECT_THROW(ulsp::mcp::detail::name_edit("a.java", text, 4, "size", "count"),
                 ulsp::core::InvariantError);
    EXPECT_THROW(ulsp::mcp::detail::name_edit("a.java", text, 400, "size", "count"),
                 ulsp::core::InvariantError);
}

TEST_F(EngineMcpAccessorRename, NorIsThePropertyDeletedUnderThem) {
    const auto r =
        call("edit_symbol", R"({"handle":"shop/Cart.kt:Cart.gone","op":"delete","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("- shop/Use.java:4  int b(Cart c) { return c.getGone(); }"),
              std::string::npos)
        << r.text;
    EXPECT_EQ(slurp(repo() / "shop/Cart.kt"), kCart);
}

/// `@JvmName("other") fun top()`: no edge to it, and no claim that nothing uses it.
TEST_F(EngineMcpAccessorRename, NorIsAnAnnotatedNameSaidToBeUnused) {
    const auto told = call("relations", R"({"handle":"shop/Named.kt:top"})");
    EXPECT_NE(told.text.find("unexplained: 1 use by its name in another language: shop/By.java:3"),
              std::string::npos)
        << told.text;
    const auto kept =
        call("edit_symbol", R"({"handle":"shop/Named.kt:top","op":"delete","apply":true})");
    EXPECT_TRUE(kept.text.starts_with("status: refused\n")) << kept.text;
    // The annotation says what Java calls it, whatever Kotlin does.
    const auto r =
        call("rename", R"({"handle":"shop/Named.kt:top","new_name":"first","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "shop/Named.kt"),
              "package shop\n@JvmName(\"other\")\nfun first(): Int { return 1 }\n");
}

} // namespace
