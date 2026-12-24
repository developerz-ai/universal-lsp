// A type used by its full name alone: a rename changes every place, or says which it does not
// know and writes nothing. It once found no use, renamed the definition and broke the rest.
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
         false},
        {"JavaAnnotation",
         {{"shop/Till.java", "package shop;\npublic @interface Till {}\n"},
          {"desk/Use.java", "package desk;\n@shop.Till\nclass Use {\n  @shop.Till() int a;\n}\n"}},
         false},
        {"Kotlin",
         {{"shop/Till.kt", "package shop\nopen class Till\n"},
          {"desk/Use.kt", "package desk\nclass Ext : shop.Till()\nclass Use {\n"
                          "  val f: shop.Till? = null\n  fun a(): Any { return shop.Till() }\n"
                          "  fun b(o: Any): Boolean { return o is shop.Till }\n"
                          "  fun c(): List<shop.Till>? { return null }\n"
                          "  fun g(): Any { return shop.Till::class }\n}\n"}},
         false},
        {"KotlinAnnotation",
         {{"shop/Till.kt", "package shop\nannotation class Till\n"},
          {"desk/Use.kt", "package desk\n@shop.Till\nclass Use {\n  @shop.Till() val a = 1\n}\n"}},
         false},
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
        EXPECT_EQ(slurp(repo() / path), applied ? renamed(text) : text) << path << '\n' << r.text;
    }
}

INSTANTIATE_TEST_SUITE_P(Languages, EngineMcpQualifiedRename,
                         testing::ValuesIn(qualified_renames()),
                         [](const auto& test) { return test.param.test; });

} // namespace
