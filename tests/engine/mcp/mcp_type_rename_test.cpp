// A rename of a type leaves no other definition with its old name: constructors, the
// destructor and what C++ defines outside the class go with it, whichever of them the
// caller names. Applied with one of them left, Java, C# and Dart no longer compile.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <utility>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;

struct TypeRename {
    std::string test;
    std::vector<std::pair<std::string, std::string>> files; // `Till` in them is the type
    std::string constructor; // or a destructor: its name, "" for none
};

std::ostream& operator<<(std::ostream& out, const TypeRename& c) {
    return out << c.test;
}

const std::vector<TypeRename>& type_renames() {
    static const std::vector<TypeRename> kCases{
        {"Java",
         {{"till/Till.java", "class Till {\n  Till() { this(1); }\n  Till(int n) {}\n"
                             "  static Till of() { return new Till(2); }\n}\n"},
          {"till/Use.java", "class Use {\n  Till run() { return new Till(3); }\n}\n"}},
         "till/Till.java:Till.Till"},
        {"Csharp",
         {{"till/Till.cs", "class Till {\n  public Till(int n) {}\n  ~Till() {}\n"
                           "  static Till Of() { return new Till(2); }\n}\n"}},
         "till/Till.cs:Till.Till"},
        {"Dart",
         {{"till/till.dart", "class Till {\n  final int n;\n  Till(this.n);\n"
                             "  factory Till.of(int n) => Till(n);\n  const Till._(this.n);\n}\n"}},
         "till/till.dart:Till.Till"},
        {"Cpp",
         {{"till/till.hpp", "#pragma once\nclass Till {\npublic:\n  explicit Till(int n);\n"
                            "  ~Till();\n  int count() const;\n};\n"},
          {"till/till.cpp", "#include \"till.hpp\"\nTill::Till(int n) {}\nTill::~Till() {}\n"
                            "int Till::count() const { return 1; }\n"},
          {"till/main.cpp", "#include \"till.hpp\"\nint main() {\n  Till t(3);\n"
                            "  return t.count();\n}\n"}},
         "till/till.hpp:Till::Till"},
        {"CppInItsClass",
         {{"till/till.hpp", "#pragma once\nclass Till {\npublic:\n  ~Till() { shut(); }\n"
                            "  Till& operator=(const Till& other) { return *this; }\n"
                            "  void shut() {}\n};\n"}},
         "till/till.hpp:Till::~Till"},
        {"CppInitializer",
         {{"till/till.hpp", "#pragma once\nnamespace shop {\nstruct Till {\n  Till(int n) {}\n"
                            "  Till() : Till(1) {}\n};\n}\n"},
          {"till/low.cpp", "#include \"till.hpp\"\nstruct Low : public shop::Till {\n  Low();\n"
                           "  Low(int n) : shop::Till(n) {}\n};\nLow::Low() : Till{2} {}\n"}},
         "till/till.hpp:shop::Till::Till"},
        {"CppInitializerOfATemplate",
         {{"till/till.hpp", "#pragma once\ntemplate <class T> struct Till {\n  Till(T n) {}\n};\n"
                            "struct Low : Till<int> {\n  Low() : Till<int>(1) {}\n};\n"}},
         ""},
        {"CppConversion",
         {{"till/till.hpp", "#pragma once\nstruct Till {};\n"},
          {"till/row.hpp", "#pragma once\n#include \"till.hpp\"\nstruct Row {\n"
                           "  operator Till() const;\n  operator const Till&() const;\n};\n"},
          {"till/row.cpp",
           "#include \"row.hpp\"\nRow::operator Till() const { return Till(); }\n"}},
         ""},
        {"CsharpConversion",
         {{"till/Till.cs", "class Till {\n"
                           "  public static implicit operator Till(int n) => null;\n}\n"},
          {"till/Row.cs", "class Row {\n"
                          "  public static explicit operator Till(Row row) => null;\n}\n"}},
         ""},
        {"CsharpDestructor",
         {{"till/Till.cs", "class Till {\n  ~Till() { Shut(); }\n  void Shut() {}\n}\n"}},
         "till/Till.cs:Till.~Till"},
        {"Typescript",
         {{"till/till.ts", "export class Till {\n  constructor(readonly n: number) {}\n}\n"
                           "export const open = () => new Till(3);\n"}},
         ""},
        // Several definitions of one type, in one scope.
        {"TypescriptMerged",
         {{"till/till.ts", "export interface Till {\n  a: number;\n}\nexport interface Till {\n"
                           "  b: number;\n}\nexport const open = (till: Till) => till.a;\n"}},
         ""},
        {"CsharpPartial",
         {{"till/Till.cs", "namespace Shop;\npartial class Till {\n  public Till(int n) {}\n"
                           "  static Till Of() { return new Till(2); }\n}\n"
                           "partial class Till {\n  int n;\n}\n"}},
         "till/Till.cs:Shop.Till.Till"},
        {"PythonUnderEachCondition",
         {{"till/till.py", "import sys\n\nif sys.platform == 'win32':\n    class Till:\n"
                           "        a = 1\nelse:\n    class Till:\n        b = 1\n"}},
         ""},
    };
    return kCases;
}

std::string renamed(std::string text) {
    for (auto at = text.find("Till"); at != std::string::npos; at = text.find("Till", at)) {
        text.replace(at, 4, "Drawer");
    }
    return text;
}

class EngineMcpTypeRename : public ulsp::test::McpFixture,
                            public testing::WithParamInterface<TypeRename> {
protected:
    void SetUp() override {
        for (const auto& [path, text] : GetParam().files) {
            spit(repo() / path, text);
        }
        start();
    }

    void expect_renamed_by(const std::string& handle) {
        const auto r =
            call("rename", R"({"handle":")" + handle + R"(","new_name":"Drawer","apply":true})");
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
        for (const auto& [path, text] : GetParam().files) {
            EXPECT_EQ(slurp(repo() / path), renamed(text)) << path;
        }
    }
};

TEST_P(EngineMcpTypeRename, TakesWhatIsCalledTheSame) {
    expect_renamed_by(GetParam().files.front().first + ":Till");
}

TEST_P(EngineMcpTypeRename, IsWhatARenameOfItsConstructorIs) {
    if (GetParam().constructor.empty()) {
        return; // `constructor` is the language's word
    }
    expect_renamed_by(GetParam().constructor);
}

INSTANTIATE_TEST_SUITE_P(Languages, EngineMcpTypeRename, testing::ValuesIn(type_renames()),
                         [](const auto& test) { return test.param.test; });

/// C++'s `: Base(1)` by an alias of the base: which class it is no edge says, and the one named by
/// a library's base is none of this project's.
class EngineMcpAliasRename : public ulsp::test::McpFixture {};

TEST_F(EngineMcpAliasRename, IsAskedAboutWhereItStandsForABase) {
    const std::string till = "struct Till {\n  Till(int n) {}\n};\nusing Base = Till;\n"
                             "struct Low : Till {\n  Low() : Base(1) {}\n};\n"
                             "struct Far : lib::Till {\n  Far() : Till(1) {}\n};\n";
    spit(repo() / "till/till.hpp", till);
    start();
    const auto base =
        call("rename", R"({"handle":"till/till.hpp:Base","new_name":"Drawer","apply":true})");
    EXPECT_TRUE(base.text.starts_with("status: refused\n")) << base.text;
    EXPECT_NE(base.text.find("till/till.hpp:6"), std::string::npos) << base.text;
    EXPECT_EQ(slurp(repo() / "till/till.hpp"), till);
    const auto type =
        call("rename", R"({"handle":"till/till.hpp:Till","new_name":"Drawer","apply":true})");
    EXPECT_TRUE(type.text.starts_with("status: applied\n")) << type.text;
    EXPECT_NE(slurp(repo() / "till/till.hpp").find("struct Far : lib::Till {\n  Far() : Till(1)"),
              std::string::npos);
}

/// Nothing that runs an operator is found, so a rename of one would leave them all behind.
class EngineMcpOperatorRename : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "till/till.hpp", text_);
        spit(repo() / "till/Till.kt", "class Till {\n  operator fun get(i: Int): Int = i\n}\n");
        start();
    }

    std::string text_ = "struct Till {\n  bool operator==(int) const { return true; }\n"
                        "  explicit operator bool() const { return true; }\n};\n";
};

TEST_F(EngineMcpOperatorRename, IsRefused) {
    for (const std::string handle :
         {"Till::operator==", "Till::operator bool", "till/Till.kt:Till.get"}) {
        const auto r =
            call("rename", R"({"handle":")" + handle + R"(","new_name":"same","apply":true})");
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find("is run by code that does not write its name"), std::string::npos)
            << r.text;
    }
    EXPECT_EQ(slurp(repo() / "till/till.hpp"), text_);
}

/// A Ruby class opened in two files: nothing says that they are of one program.
class EngineMcpSymbolParts : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "lib/a.rb", one_);
        spit(repo() / "lib/b.rb", other_);
        spit(repo() / "web/till.ts", "export interface Till {\n  a: number;\n}\n"
                                     "export interface Till {\n  b: number;\n}\n");
        start();
    }

    std::string one_ = "class Till\n  def a; end\nend\n";
    std::string other_ = "class Till\n  def b\n    Till.new\n  end\nend\n";
};

TEST_F(EngineMcpSymbolParts, ARenameOfOneIsRefusedAndTheOthersListed) {
    const std::string half = R"({"handle":"lib/a.rb:Till","new_name":"Drawer","apply":true)";
    const auto refused = call("rename", half + "}");
    EXPECT_TRUE(refused.text.starts_with("status: refused\n")) << refused.text;
    EXPECT_NE(refused.text.find("2 places are of another definition that may be this symbol's"),
              std::string::npos)
        << refused.text;
    EXPECT_NE(refused.text.find("other definitions that may be this symbol's, and their uses "
                                "(2):\n- lib/b.rb:1  class Till\n- lib/b.rb:3  Till.new\n"),
              std::string::npos)
        << refused.text;
    EXPECT_EQ(slurp(repo() / "lib/a.rb"), one_);

    const auto kept = call("rename", half + R"(,"keep":["lib/b.rb"]})");
    EXPECT_TRUE(kept.text.starts_with("status: applied\n")) << kept.text;
    EXPECT_EQ(slurp(repo() / "lib/a.rb"), renamed(one_));
    EXPECT_EQ(slurp(repo() / "lib/b.rb"), other_);
}

TEST_F(EngineMcpSymbolParts, ARenameToldToTakesThemAll) {
    const auto r = call("rename", R"({"handle":"lib/a.rb:Till","new_name":"Drawer",)"
                                  R"("allow_heuristic":true,"apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "lib/a.rb"), renamed(one_));
    EXPECT_EQ(slurp(repo() / "lib/b.rb"), renamed(other_));
}

TEST_F(EngineMcpSymbolParts, ADeleteOfOneSaysWhichStay) {
    const auto preview = [&](const std::string& handle) {
        return call("edit_symbol", R"({"handle":")" + handle + R"(","op":"delete"})").text;
    };
    const std::string outline = call("symbol", R"({"file":"web/till.ts"})").text;
    const auto second = outline.rfind("interface Till");
    ASSERT_NE(second, std::string::npos) << outline;
    const auto handle = outline.find('#', second);
    const auto script = preview(outline.substr(handle, outline.find('\n', handle) - handle));
    EXPECT_NE(script.find("defined elsewhere too, which stays (1):\n- interface Till "
                          "(web/till.ts:1) #"),
              std::string::npos)
        << script;
    EXPECT_EQ(script.find("may be another symbol"), std::string::npos) << script;
    const auto ruby = preview("lib/a.rb:Till");
    EXPECT_NE(ruby.find("- class Till (lib/b.rb:1) #"), std::string::npos) << ruby;
    EXPECT_NE(ruby.find("  (may be another symbol of that name)\n"), std::string::npos) << ruby;
    EXPECT_EQ(preview("lib/a.rb:Till.a").find("defined elsewhere"), std::string::npos);
}

/// `body=` is called by an assignment, which writes `body`.
class EngineMcpSetter : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "lib/note.rb", note_);
        spit(repo() / "lib/use.rb", use_);
        start();
    }

    std::string note_ = "class Note\n  def body=(v)\n    @body = v\n  end\nend\n";
    std::string use_ = "note = Note.new\nnote.body = 1\n";
};

TEST_F(EngineMcpSetter, IsNotRenamedByTheNameItIsDefinedBy) {
    const auto r = call("rename", R"({"handle":"Note#body=","new_name":"text","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("body= is what an assignment calls (`x.body = 1`)"), std::string::npos)
        << r.text;
    EXPECT_EQ(slurp(repo() / "lib/note.rb"), note_);
}

} // namespace
