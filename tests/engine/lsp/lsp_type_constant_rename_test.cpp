// A rename of what a type gives by name, its constant or a member of its enum, reaches the
// files that name it through the type. In Python the class body's scope has the name too,
// so it is a local there: one that every importer of the class may name.
#include "lsp_navigation_fixture.hpp"

#include <set>

namespace ulsp::test {
namespace {

struct TypeConstant {
    std::string name;
    std::string language;
    std::string path;
    std::string text; // `|` is the cursor, at the definition
    std::size_t here; // edits in it
    std::string user;
    std::string uses; // names it once
};

const std::vector<TypeConstant>& type_constants() {
    static const std::vector<TypeConstant> kCases{
        {"JavaConstant", "java", "shop/Conf.java",
         "package shop;\npublic class Conf {\n  public static final int |LIMIT = 1;\n"
         "  int top() { return LIMIT; }\n}\n",
         2, "shop/Use.java", "package shop;\nclass Use {\n  int run() { return Conf.LIMIT; }\n}\n"},
        {"JavaEnum", "java", "shop/Color.java", "package shop;\npublic enum Color { |RED, BLUE }\n",
         1, "shop/Paint.java",
         "package shop;\nclass Paint {\n  Color run() { return Color.RED; }\n}\n"},
        {"CsharpConstant", "csharp", "shop/Conf.cs",
         "namespace Shop;\npublic class Conf {\n  public const int |Limit = 1;\n"
         "  int Top() { return Limit; }\n}\n",
         2, "shop/Use.cs", "namespace Shop;\nclass Use {\n  int Run() { return Conf.Limit; }\n}\n"},
        {"CsharpEnum", "csharp", "shop/Color.cs",
         "namespace Shop;\npublic enum Color { |Red, Blue }\n", 1, "shop/Paint.cs",
         "namespace Shop;\nclass Paint {\n  Color Run() { return Color.Red; }\n}\n"},
        {"SwiftConstant", "swift", "Sources/Shop/Conf.swift",
         "struct Conf {\n  static let |limit = 1\n  func top() -> Int { return Conf.limit }\n}\n",
         2, "Sources/Shop/Use.swift", "func run() -> Int { return Conf.limit }\n"},
        {"SwiftEnum", "swift", "Sources/Shop/Color.swift",
         "enum Color {\n  case |red\n  case blue\n}\n", 1, "Sources/Shop/Paint.swift",
         "func paint() -> Color { return Color.red }\n"},
        {"PythonConstant", "python", "conf.py",
         "class Conf:\n    |LIMIT = 1\n\n    def top(self):\n        return Conf.LIMIT\n", 2,
         "use.py", "from conf import Conf\n\n\ndef run():\n    return Conf.LIMIT\n"},
        {"PythonConstantUsedInTheClassBody", "python", "size.py",
         "class Size:\n    |BASE = 1\n    TOP = BASE * 2\n", 2, "use_size.py",
         "from size import Size\n\n\ndef run():\n    return Size.BASE\n"},
        {"PythonEnum", "python", "color.py",
         "from enum import Enum\n\n\nclass Color(Enum):\n    |RED = 1\n    BLUE = 2\n", 1,
         "paint.py", "from color import Color\n\n\ndef paint():\n    return Color.RED\n"},
    };
    return kCases;
}

class LspTypeConstantRename : public LspNavigation,
                              public testing::WithParamInterface<TypeConstant> {
protected:
    void SetUp() override {
        std::string saved = GetParam().text;
        spit(repo() / GetParam().path, saved.erase(saved.find('|'), 1));
        spit(repo() / GetParam().user, GetParam().uses);
        LspNavigation::SetUp();
    }

    static std::size_t edits(const Reply& reply, const std::string& uri) {
        const auto list = reply.result().require("changes").field(uri);
        return list.present() ? list.elements().size() : 0;
    }
};

TEST_P(LspTypeConstantRename, ReachesTheFilesThatNameItThroughTheType) {
    const TypeConstant& c = GetParam();
    const auto cursor = c.text.find('|');
    const auto line = c.text.rfind('\n', cursor) + 1; // npos + 1 is 0
    const auto row = static_cast<std::uint32_t>(std::ranges::count(c.text.substr(0, cursor), '\n'));
    std::string text = c.text;
    text.erase(cursor, 1);
    open(uri(c.path), text, c.language);
    std::string params = at(uri(c.path), row, static_cast<std::uint32_t>(cursor - line));
    params.pop_back();
    const auto reply = request("textDocument/rename", params + R"(,"newName":"renamed"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(edits(reply, uri(c.path)), c.here) << dump(reply);
    EXPECT_EQ(edits(reply, uri(c.user)), 1U) << dump(reply);
    EXPECT_EQ(edited_places(reply).size(), c.here + 1) << dump(reply);
}

INSTANTIATE_TEST_SUITE_P(Languages, LspTypeConstantRename, testing::ValuesIn(type_constants()),
                         [](const auto& test) { return test.param.name; });

class LspShortAttribute : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "Audit.cs", kAudit);
        spit(repo() / "Use.cs", "using Shop;\nclass Use {\n  [Audit] void A() { }\n}\n");
        LspNavigation::SetUp();
    }

    const std::string kAudit =
        "using System;\nnamespace Shop;\npublic class AuditAttribute : Attribute { }\n";
};

// C#'s `[Audit]` follows the name of `AuditAttribute`.
TEST_F(LspShortAttribute, IsRenamedAsItIsWritten) {
    open(uri("Audit.cs"), kAudit, "csharp");
    std::string params = at(uri("Audit.cs"), 2, 13);
    params.pop_back();
    const auto reply = request("textDocument/rename", params + R"(,"newName":"TraceAttribute"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    const auto edits = reply.result().require("changes").field(uri("Use.cs"));
    ASSERT_TRUE(edits.present()) << dump(reply);
    EXPECT_EQ(changed(reply), (std::set{uri("Audit.cs"), uri("Use.cs")}));
    ASSERT_EQ(edits.elements().size(), 1U) << dump(reply);
    EXPECT_EQ(edits.elements().front().require("newText").as_string(), "Trace");
}

TEST_F(LspShortAttribute, IsRenamedInAFileThatWasNeverSaved) {
    open(uri("Audit.cs"), kAudit, "csharp");
    open(uri("New.cs"), "using Shop;\nclass New {\n  [Audit] void A() { }\n}\n", "csharp");
    std::string params = at(uri("Audit.cs"), 2, 13);
    params.pop_back();
    params += R"(,"newName":"TraceAttribute"})";
    const auto reply = request("textDocument/rename", params);
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(edited_places(reply),
              (std::vector<Loc>{{"Audit.cs", 2, 13}, {"New.cs", 2, 3}, {"Use.cs", 2, 3}}))
        << dump(reply);
    // Of two that are called so the new file does not say which.
    spit(repo() / "Else.cs", "using System;\nnamespace Else;\n"
                             "public class AuditAttribute : Attribute { }\n");
    settle_index();
    const auto refused = request("textDocument/rename", params);
    EXPECT_NE(refused.message().find("`Audit` in New.cs:3"), std::string::npos)
        << refused.message();
}

// `[Trace]` is no compiler's to say where a type has each of the two names. The whole name is.
TEST_F(LspShortAttribute, IsNamedWholeWhereItsNewShortNameIsTaken) {
    open(uri("Audit.cs"), kAudit, "csharp");
    const std::string use = "using Shop;\nclass New {\n  [Audit] void A() { }\n}\n";
    open(uri("New.cs"), use, "csharp");
    const auto written = [&](const std::string& now) {
        std::string params = at(uri("Audit.cs"), 2, 13);
        params.pop_back();
        const auto reply =
            request("textDocument/rename", params + R"(,"newName":")" + now + R"("})");
        EXPECT_EQ(reply.error(), 0) << reply.message();
        std::set<std::string> out;
        for (const auto* path : {"New.cs", "Use.cs"}) {
            for (const auto& edit :
                 reply.result().require("changes").require(uri(path)).elements()) {
                out.emplace(edit.require("newText").as_string());
            }
        }
        return out;
    };
    EXPECT_EQ(written("TraceAttribute"), std::set<std::string>{"Trace"});
    open(uri("Trace.cs"), "using System;\nnamespace Shop;\npublic class Trace : Attribute { }\n",
         "csharp");
    EXPECT_EQ(written("TraceAttribute"), std::set<std::string>{"TraceAttribute"}); // not saved
    open(uri("Log.cs"),
         "using System;\nnamespace Shop;\npublic class LogAttribute : Attribute { }\n", "csharp");
    EXPECT_EQ(written("Log"), std::set<std::string>{"@Log"});
    spit(repo() / "Mark.cs", "using System;\nnamespace Shop;\npublic class Mark : Attribute { }\n");
    settle_index();
    EXPECT_EQ(written("MarkAttribute"), std::set<std::string>{"MarkAttribute"});
}

// The index was not asked for a type of the short name where it has not the one that is renamed.
TEST_F(LspShortAttribute, OfATypeThatWasNeverSavedIsNamedWholeWhereItsNewShortNameIsTaken) {
    spit(repo() / "Mark.cs", "using System;\nnamespace Shop;\npublic class Mark : Attribute { }\n");
    settle_index();
    const auto tally = uri("Tally.cs");
    open(tally,
         "using System;\nnamespace Shop;\npublic class TallyAttribute : Attribute { }\n"
         "class New {\n  [Tally] void A() { }\n}\n",
         "csharp");
    std::string params = at(tally, 2, 13);
    params.pop_back();
    const auto reply = request("textDocument/rename", params + R"(,"newName":"MarkAttribute"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    const auto edits = reply.result().require("changes").require(tally).elements();
    EXPECT_EQ(edits.size(), 2U) << dump(reply);
    for (const auto& edit : edits) {
        EXPECT_EQ(edit.require("newText").as_string(), "MarkAttribute") << dump(reply);
    }
}

// A type is called `Trace`, and `[TraceAttribute]` may be the `TraceAttributeAttribute` too.
TEST_F(LspShortAttribute, IsNamedAsItIsWhereItsWholeNameIsShortForAnother) {
    spit(repo() / "Trace.cs", "using System;\nnamespace Shop;\npublic class Trace : Attribute { }\n"
                              "public class TraceAttributeAttribute : Attribute { }\n");
    settle_index();
    open(uri("Audit.cs"), kAudit, "csharp");
    std::string params = at(uri("Audit.cs"), 2, 13);
    params.pop_back();
    const auto reply = request("textDocument/rename", params + R"(,"newName":"TraceAttribute"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    const auto edits = reply.result().require("changes").require(uri("Use.cs")).elements();
    ASSERT_EQ(edits.size(), 1U) << dump(reply);
    EXPECT_EQ(edits.front().require("newText").as_string(), "@TraceAttribute");
}

// The index proved that one to mean the other `AuditAttribute`, and it stands as it did.
TEST_F(LspShortAttribute, OfAnotherTypeInATextThatWasEditedIsLeftAlone) {
    const std::string far = "using Else;\nclass Far {\n  [Audit] void A() { }\n}\n";
    spit(repo() / "Else.cs", "using System;\nnamespace Else;\n"
                             "public class AuditAttribute : Attribute { }\n");
    spit(repo() / "Far.cs", far);
    settle_index();
    open(uri("Audit.cs"), kAudit, "csharp");
    open(uri("Far.cs"), "// said\n" + far, "csharp");
    std::string params = at(uri("Audit.cs"), 2, 13);
    params.pop_back();
    const auto reply = request("textDocument/rename", params + R"(,"newName":"TraceAttribute"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(edited_places(reply), (std::vector<Loc>{{"Audit.cs", 2, 13}, {"Use.cs", 2, 3}}))
        << dump(reply);
}

// The saved text has a `[Tally]` that nothing explains, and the editor has it no more.
TEST_F(LspShortAttribute, OfATypeThatWasNeverSavedIsAskedOfTheTextThatIsShown) {
    spit(repo() / "Late.cs", "class Late {\n  [Tally] void A() { }\n}\n");
    settle_index();
    const auto tally = uri("Tally.cs");
    open(tally, "using System;\nnamespace Shop;\npublic class TallyAttribute : Attribute { }\n",
         "csharp");
    std::string params = at(tally, 2, 13);
    params.pop_back();
    params += R"(,"newName":"CountAttribute"})";
    EXPECT_NE(request("textDocument/rename", params).message().find("`Tally` in Late.cs:2"),
              std::string::npos);
    open(uri("Late.cs"), "class Late {\n  void A() { }\n}\n", "csharp");
    const auto reply = request("textDocument/rename", params);
    EXPECT_EQ(reply.error(), 0) << reply.message();
}

// Any edit in a file that has one stopped the rename.
TEST_F(LspShortAttribute, IsRenamedWhereItStandsInATextThatWasEdited) {
    open(uri("Audit.cs"), kAudit, "csharp");
    open(uri("Use.cs"), "// said\nusing Shop;\n\nclass Use {\n  [Audit] void A() { }\n}\n",
         "csharp");
    std::string params = at(uri("Audit.cs"), 2, 13);
    params.pop_back();
    const auto reply = request("textDocument/rename", params + R"(,"newName":"TraceAttribute"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(edited_places(reply), (std::vector<Loc>{{"Audit.cs", 2, 13}, {"Use.cs", 4, 3}}))
        << dump(reply);
}

// Where it stood in the text that was indexed another may stand now.
TEST_F(LspShortAttribute, StopsTheRenameInATextThatWasEdited) {
    open(uri("Audit.cs"), kAudit, "csharp");
    const std::string use = "using Else;\nclass Use {\n  [Audit] void A() { }\n}\n";
    open(uri("Use.cs"), use, "csharp");
    std::string params = at(uri("Audit.cs"), 2, 13);
    params.pop_back();
    const auto reply = request("textDocument/rename", params + R"(,"newName":"TraceAttribute"})");
    EXPECT_NE(reply.error(), 0) << dump(reply);
}

class LspProjection : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "Till.cs", kTill);
        LspNavigation::SetUp();
    }

    /// Renames the field where the editor shows `before` above the file.
    void is_renamed_below(const std::string& before, std::uint32_t lines) {
        open(uri("Till.cs"), before + kTill, "csharp");
        std::string params = at(uri("Till.cs"), lines + 1, 6);
        params.pop_back();
        const auto reply = request("textDocument/rename", params + R"(,"newName":"fee"})");
        ASSERT_EQ(reply.error(), 0) << reply.message();
        EXPECT_EQ(edited_places(reply), (std::vector<Loc>{{"Till.cs", lines + 1, 6},
                                                          {"Till.cs", lines + 2, 28},
                                                          {"Till.cs", lines + 2, 33}}))
            << dump(reply);
        std::multiset<std::string> written;
        for (const auto& edit :
             reply.result().require("changes").require(uri("Till.cs")).elements()) {
            written.emplace(edit.require("newText").as_string());
        }
        EXPECT_EQ(written, (std::multiset<std::string>{"fee", "fee", "level = "}));
    }

    const std::string kTill =
        "class Till {\n  int level = 1;\n  object A() { return new { this.level }; }\n}\n";
};

// C#'s `new { this.level }` calls a member by what it reads: who reads that one finds it still.
TEST_F(LspProjection, KeepsTheNameOfTheMember) {
    is_renamed_below("", 0);
}

TEST_F(LspProjection, KeepsTheNameOfTheMemberInATextThatWasEdited) {
    is_renamed_below("// said\n", 1);
}

} // namespace
} // namespace ulsp::test
