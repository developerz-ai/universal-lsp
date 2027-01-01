// What a rename of a local refuses, and that it then says why: a name that already
// means something else there, a use that is not proven, a name other files may use.
#include "lsp_navigation_fixture.hpp"

#include <set>

namespace ulsp::test {
namespace {

struct Refusal {
    std::string name;
    std::string path;
    std::string language;
    std::string text; // `|` is the cursor
    std::string new_name;
    std::string because;
};

void PrintTo(const Refusal& r, std::ostream* out) {
    *out << r.name;
}

const std::vector<Refusal>& refusals() {
    static const std::vector<Refusal> kRefusals{
        {"ANameTheScopeHas", "src/r1.ts", "typescript",
         "function f(|a: number) { const b = 1; return a + b; }\n", "b", "already means"},
        {"ANameAnInnerScopeHas", "src/r2.ts", "typescript",
         "function f(|a: number) { { const c = 1; g(a, c); } }\n", "c", "already means"},
        {"ANameTheClosureReads", "src/r3.ts", "typescript",
         "function f(outer: number) { return (|a: number) => a + outer; }\n", "outer",
         "already means"},
        {"AKeyword", "src/r4.js", "javascript", "function f(|a) { return a; }\n", "class",
         "is a word of the language itself"},
        {"AKeywordTypeScript", "src/r4.ts", "typescript", "function f(|a: number) { return a; }\n",
         "class", "is no name here"},
        {"PythonShadowing", "pkg/r6.py", "python",
         "def f(|a):\n    total = 1\n    return a + total\n", "total", "already means"},
        {"APytestFixture", "pkg/test_r11.py", "python",
         "def test_total(|store):\n    return store\n", "shop", "by its name"},
        {"GoShortVariable", "shop/r7.go", "go",
         "package shop\n\nfunc F(|a int) int {\n\tb := 1\n\treturn a + b\n}\n", "b",
         "already means"},
        // Over an enum the label is its member, over an `int` the constant.
        {"JavaCaseLabel", "src/R9.java", "java",
         "class R9 {\n  int f(int n) {\n    final int |red = 1;\n"
         "    switch (n) { case red: return 1; }\n    return red;\n  }\n}\n",
         "blue", "R9.java:4"},
        // `switch` stands in a method whose type has a member of the name.
        {"JavaCaseLabelInAMethodOfItsType", "src/R10.java", "java",
         "class R10 {\n  int red;\n  R10 f(int n) {\n    final int |red = 1;\n"
         "    switch (n) { case red: return this; }\n    return null;\n  }\n}\n",
         "blue", "R10.java:5"},
        // The text of a macro names a variable of the function that uses it.
        {"CMacroOfTheFile", "src/m1.c", "c",
         "#define CHECK_M1(x) if (!(x)) { ret = -1; goto out; }\n\nint f(int n)\n{\n"
         "  int |ret = 0;\n  CHECK_M1(n);\nout:\n  return ret;\n}\n",
         "rc", "m1.c:1"},
        {"CMacroOfAHeader", "src/m2.c", "c",
         "#include \"m2.h\"\n\nint f(int n)\n{\n  int |ret = 0;\n  CHECK_M2(n);\nout:\n"
         "  return ret;\n}\n",
         "rc", "m2.h:1"},
        {"CMacroUsedByAMacro", "src/m3.cpp", "cpp",
         "#define FAIL_M3 ret = -1\n#define CHECK_M3(x) if (!(x)) { FAIL_M3; }\n"
         "int f(int n) {\n  int |ret = 0;\n  CHECK_M3(n);\n  return ret;\n}\n",
         "rc", "m3.cpp:1"},
        {"RustLet", "src/r8.rs", "rust", "fn f(|a: u32) -> u32 { let b = 1; a + b }\n", "b",
         "already means"},
    };
    return kRefusals;
}

class LspLocalRename : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "src/both.ts", saved(kBoth));
        spit(repo() / "src/own_name.ts", saved(kOwnName));
        spit(repo() / "src/imports_own.ts", kImports);
        spit(repo() / "src/beside.ts", saved(kBeside));
        spit(repo() / "src/lone.ts", saved(kLone));
        spit(repo() / "src/lone_beside.ts",
             "import { lone } from \"./lone\";\n"
             "export function both(o: any) { return lone + o.lone; }\n");
        spit(repo() / "src/Point.java", saved(kRecord));
        spit(repo() / "src/m2.h", "#define CHECK_M2(x) if (!(x)) { ret = -1; goto out; }\n");
        LspNavigation::SetUp();
    }

    static std::string saved(std::string text) { return text.erase(text.find('|'), 1); }

    const std::string kBoth = "export class C {\n"
                              "  constructor(private |store: string) { store.trim(); }\n"
                              "  size(): number { return this.store.length; }\n}\n";
    const std::string kOwnName = "export const |total = 1;\nexport const made = { total };\n";
    const std::string kImports = "import { total } from \"./own_name\";\n"
                                 "export const kept = { total };\n";
    const std::string kBeside = "export const |total = 1;\n"
                                "export function sum(o: any) { return total + o.total; }\n";
    const std::string kLone = "export const |lone = 1;\n";
    const std::string kRecord =
        "record Point(int |x, int y) { int sum() { return x + y + x(); } }\n";

    Reply rename(const std::string& path, const std::string& language, std::string text,
                 const std::string& new_name) {
        const auto cursor = text.find('|');
        const auto line = text.rfind('\n', cursor) + 1; // npos + 1 is 0
        const auto row =
            static_cast<std::uint32_t>(std::ranges::count(text.substr(0, cursor), '\n'));
        text.erase(cursor, 1);
        open(uri(path), text, language);
        std::string params = at(uri(path), row, static_cast<std::uint32_t>(cursor - line));
        params.pop_back();
        return request("textDocument/rename", params + R"(,"newName":")" + new_name + R"("})");
    }
};

class LspLocalRenameRefusal : public LspLocalRename, public testing::WithParamInterface<Refusal> {};

TEST_P(LspLocalRenameRefusal, SaysWhy) {
    const Refusal& r = GetParam();
    const auto reply = rename(r.path, r.language, r.text, r.new_name);
    EXPECT_NE(reply.error(), 0) << dump(reply);
    EXPECT_NE(reply.message().find(r.because), std::string::npos) << reply.message();
}

INSTANTIATE_TEST_SUITE_P(Cases, LspLocalRenameRefusal, testing::ValuesIn(refusals()),
                         [](const auto& test) { return test.param.name; });

// `store` is a parameter and a property: its scope proves the one, the index the other.
TEST_F(LspLocalRename, AParameterPropertyIsRenamedAsBoth) {
    const auto reply = rename("src/both.ts", "typescript", kBoth, "held");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply), std::set{uri("src/both.ts")});
    EXPECT_EQ(edited_places(reply).size(), 3U) << dump(reply);
}

// `{ total }` of a file's own constant: the key is no part of the name either, here or
// in a file that imports it.
TEST_F(LspLocalRename, AFilesOwnNameKeepsAShorthandKey) {
    const auto reply = rename("src/own_name.ts", "typescript", kOwnName, "sum");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply).size(), 2U) << dump(reply);
    for (const std::string file : {"src/own_name.ts", "src/imports_own.ts"}) {
        std::vector<std::string> written;
        for (const auto& edit : reply.result().require("changes").require(uri(file)).elements()) {
            written.emplace_back(edit.require("newText").as_string());
        }
        std::ranges::sort(written);
        EXPECT_EQ(written, (std::vector<std::string>{"sum", "total: sum"})) << file;
    }
}

// An edge says that `sum` uses `total`, not where in it.
TEST_F(LspLocalRename, AMemberOfAnotherValueBesideAFilesOwnNameStays) {
    const auto reply = rename("src/beside.ts", "typescript", kBeside, "sums");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply), std::set{uri("src/beside.ts")});
    EXPECT_EQ(edited_places(reply).size(), 2U) << dump(reply);
}

// In a file that imports the name the text tells them apart: `lone` is the import.
TEST_F(LspLocalRename, AMemberBesideAnImportedNameStays) {
    const auto reply = rename("src/lone.ts", "typescript", kLone, "only");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply), (std::set{uri("src/lone.ts"), uri("src/lone_beside.ts")}));
    std::vector<std::string> edited;
    for (const auto& edit :
         reply.result().require("changes").require(uri("src/lone_beside.ts")).elements()) {
        const auto start = edit.require("range").require("start");
        edited.push_back(std::to_string(start.require("line").as_uint32()) + ":" +
                         std::to_string(start.require("character").as_uint32()));
    }
    std::ranges::sort(edited);
    EXPECT_EQ(edited, (std::vector<std::string>{"0:9", "1:38"})) << dump(reply);
}

// `x()` is the accessor that the component `x` makes: it is renamed with it.
TEST_F(LspLocalRename, AJavaRecordComponentTakesItsAccessorWithIt) {
    const auto reply = rename("src/Point.java", "java", kRecord, "left");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply), std::set{uri("src/Point.java")});
    EXPECT_EQ(edited_places(reply).size(), 3U) << dump(reply);
}

// Its parameter, a member, and a macro that the function does not use: none is the variable.
TEST_F(LspLocalRename, AMacroThatMeansSomethingElseIsNoUse) {
    const auto reply = rename("src/m4.c", "c",
                              "#define LEN_M4(len) ((len)->size)\n#define SIZE_M4(v) ((v)->len)\n"
                              "#define FAR_M4 len = 1\n\nint f(struct v *v)\n{\n"
                              "  int |len = SIZE_M4(v);\n  return len + LEN_M4(v);\n}\n",
                              "n");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply), std::set{uri("src/m4.c")});
    EXPECT_EQ(edited_places(reply).size(), 2U) << dump(reply);
}

TEST_F(LspLocalRename, AShorthandPropertyKeepsItsKey) {
    const auto reply = rename("src/k1.ts", "typescript",
                              "function f(|total: number) { return { total }; }\n", "sum");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_NE(dump(reply).find("total: sum"), std::string::npos) << dump(reply);
}

TEST_F(LspLocalRename, APhpVariableKeepsItsSigil) {
    const auto reply =
        rename("src/k2.php", "php", "<?php\nfunction f($|total) { return $total; }\n", "sum");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_NE(dump(reply).find("\"$sum\""), std::string::npos) << dump(reply);
}

} // namespace
} // namespace ulsp::test
