// A rename of a type in an editor takes what other definitions call the same: its
// constructors, its destructor, what stands outside the class (indexer::NameUses::along),
// from the class and from any of them alike.
#include "lsp_navigation_fixture.hpp"

#include <map>
#include <ostream>

namespace ulsp::test {
namespace {

struct TypeRename {
    std::string test;
    std::string language;
    std::string path;
    std::string text; // `Till` in it is the type; `|` before each place asked from
    std::string other;
    std::string uses;
};

std::ostream& operator<<(std::ostream& out, const TypeRename& c) {
    return out << c.test;
}

const std::vector<TypeRename>& type_renames() {
    static const std::vector<TypeRename> kCases{
        {"Java", "java", "till/Till.java", "class |Till {\n  |Till() {}\n  |Till(int n) {}\n}\n",
         "till/Use.java", "class Use {\n  Till run() { return new Till(3); }\n}\n"},
        {"Csharp", "csharp", "till/Till.cs",
         "class |Till {\n  public |Till(int n) {}\n  ~Till() {}\n}\n", "till/Use.cs",
         "class Use {\n  Till Run() { return new Till(3); }\n}\n"},
        {"Cpp", "cpp", "till/till.hpp",
         "#pragma once\nclass |Till {\npublic:\n  explicit |Till(int n);\n  ~Till();\n"
         "  int count() const;\n};\n",
         "till/till.cpp",
         "#include \"till.hpp\"\nTill::Till(int n) {}\nTill::~Till() {}\n"
         "int Till::count() const { return 1; }\n"},
    };
    return kCases;
}

std::string without_marks(std::string text) {
    std::erase(text, '|');
    return text;
}

std::string renamed(std::string text) {
    for (auto at = text.find("Till"); at != std::string::npos; at = text.find("Till", at)) {
        text.replace(at, 4, "Drawer");
    }
    return text;
}

/// `text`, ASCII, with the edits of `reply` for `file`.
std::string edited(const Reply& reply, const std::string& file, const std::string& text) {
    std::map<std::size_t, std::pair<std::size_t, std::string>, std::greater<>> edits;
    const auto offset = [&](const rpc::JsonValue& position) {
        std::size_t at = 0;
        for (auto line = position.require("line").as_uint32(); line > 0; --line) {
            at = text.find('\n', at) + 1;
        }
        return at + position.require("character").as_uint32();
    };
    for (const auto& edit : reply.result().require("changes").require(file).elements()) {
        const auto range = edit.require("range");
        edits[offset(range.require("start"))] = {offset(range.require("end")),
                                                 std::string(edit.require("newText").as_string())};
    }
    std::string out = text;
    for (const auto& [begin, edit] : edits) {
        out.replace(begin, edit.first - begin, edit.second);
    }
    return out;
}

class LspTypeRename : public LspNavigation, public testing::WithParamInterface<TypeRename> {
protected:
    void SetUp() override {
        spit(repo() / GetParam().path, without_marks(GetParam().text));
        spit(repo() / GetParam().other, GetParam().uses);
        LspNavigation::SetUp();
    }
};

TEST_P(LspTypeRename, TakesWhatIsCalledTheSameFromWhicheverIsAsked) {
    const TypeRename& c = GetParam();
    const std::string text = without_marks(c.text);
    const auto here = uri(c.path);
    open(here, text, c.language);
    std::size_t marks = 0;
    for (auto at = c.text.find('|'); at != std::string::npos; at = c.text.find('|', at + 1)) {
        const auto cursor = at - marks++;
        const auto line = cursor == 0 ? 0 : text.rfind('\n', cursor - 1) + 1;
        const auto row =
            static_cast<std::uint32_t>(std::ranges::count(text.substr(0, cursor), '\n'));
        const auto reply = request("textDocument/rename",
                                   R"({"textDocument":{"uri":")" + here + R"("},"position":)" +
                                       position(row, static_cast<std::uint32_t>(cursor - line)) +
                                       R"(,"newName":"Drawer"})");
        ASSERT_EQ(reply.error(), 0) << reply.message();
        EXPECT_EQ(edited(reply, here, text), renamed(text)) << "asked at line " << row + 1;
        EXPECT_EQ(edited(reply, uri(c.other), c.uses), renamed(c.uses));
    }
    EXPECT_GE(marks, 2U);
}

INSTANTIATE_TEST_SUITE_P(Languages, LspTypeRename, testing::ValuesIn(type_renames()),
                         [](const auto& test) { return test.param.test; });

/// The same of a symbol's other definitions: those in its scope go with it, those another
/// file may add to it stop the rename.
class LspSymbolParts : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "till/till.ts", merged_);
        spit(repo() / "till/a.cs", "namespace Shop;\npartial class Till {\n}\n");
        spit(repo() / "till/b.cs", "namespace Shop;\npartial class Till {\n}\n");
        LspNavigation::SetUp();
    }

    Reply rename(const std::string& file, std::uint32_t line, std::uint32_t character) {
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + file +
                                                  R"("},"position":)" + position(line, character) +
                                                  R"(,"newName":"Drawer"})");
    }

    std::string merged_ = "export interface Till {\n  a: number;\n}\n"
                          "export interface Till {\n  b: number;\n}\n"
                          "export const open = (till: Till) => till.a;\n";
};

TEST_F(LspSymbolParts, OfOneScopeAreRenamedTogether) {
    const auto here = uri("till/till.ts");
    open(here, merged_, "typescript");
    for (const std::uint32_t line : {0U, 3U}) {
        const auto reply = rename(here, line, 17);
        ASSERT_EQ(reply.error(), 0) << reply.message();
        EXPECT_EQ(edited(reply, here, merged_), renamed(merged_)) << "asked at line " << line + 1;
    }
}

TEST_F(LspSymbolParts, OfAnotherFileStopTheRename) {
    const auto here = uri("till/a.cs");
    open(here, slurp(repo() / "till/a.cs"), "csharp");
    const auto reply = rename(here, 1, 14);
    EXPECT_NE(reply.error(), 0);
    EXPECT_NE(std::string(reply.message()).find("may be this symbol's (till/b.cs:2)"),
              std::string::npos)
        << reply.message();
}

/// A property that a file of another language uses by its getter.
class LspAccessorRename : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "till/Cart.kt", cart_);
        spit(repo() / "till/Use.java", "package till;\nclass Use {\n"
                                       "  int a(Cart c) { return c.getSize(); }\n}\n");
        LspNavigation::SetUp();
    }

    std::string cart_ = "package till\nclass Cart(val size: Int, val name: String)\n";
};

TEST_F(LspAccessorRename, IsRefusedAndNamesThePlace) {
    const auto here = uri("till/Cart.kt");
    open(here, cart_, "kotlin");
    const auto rename = [&](std::uint32_t character) {
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + here +
                                                  R"("},"position":)" + position(1, character) +
                                                  R"(,"newName":"count"})");
    };
    const auto refused = rename(15);
    EXPECT_NE(refused.error(), 0);
    EXPECT_NE(std::string(refused.message()).find("accessor of another language (till/Use.java:3)"),
              std::string::npos)
        << refused.message();
    const auto unused = rename(30); // `name`, which nothing there reads
    EXPECT_EQ(unused.error(), 0) << unused.message();
}

} // namespace
} // namespace ulsp::test
