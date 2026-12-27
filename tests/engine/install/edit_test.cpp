// The byte-preserving editors under `ulsp install`: JSON/JSONC members, marked
// text blocks, and the dry-run diff.
#include "engine/install/diff.hpp"
#include "engine/install/json_edit.hpp"
#include "engine/install/text_block.hpp"
#include "install/json_scan.hpp"

#include <gtest/gtest.h>

#include <array>

namespace {

using ulsp::install::FlatObject;
using ulsp::install::insert_member;
using ulsp::install::remove_member;

const std::vector<std::string> kServers{"mcpServers"};

const FlatObject kValue{{"command", std::string("/opt/ulsp")},
                        {"args", std::vector<std::string>{"serve", "--mcp"}}};

std::string inserted(std::string_view text, std::vector<std::string> path) {
    const auto out = insert_member(text, path, "ulsp", kValue);
    EXPECT_TRUE(out) << (out ? "" : out.error().what());
    return out ? out.value() : std::string{};
}

std::string removed(std::string_view text, std::vector<std::string> path) {
    const auto out = remove_member(text, path, "ulsp");
    EXPECT_TRUE(out) << (out ? "" : out.error().what());
    return out ? out.value() : std::string{};
}

TEST(EngineInstallJson, HalfASurrogatePairIsNoPartOfAnotherCharacter) {
    using ulsp::install::detail::walk;
    const auto key = [](const std::string& escaped) {
        const auto found = walk("{\"" + escaped + "\": 1}", {});
        EXPECT_TRUE(found) << escaped;
        return found ? found.value().objects.at(0).members.at(0).key : std::string();
    };
    EXPECT_EQ(key(R"(\ud83d\ude00)"), "\U0001f600");
    EXPECT_EQ(key(R"(\ud83d\u0041)"), "\ufffdA");
    EXPECT_EQ(key(R"(\ud83d\ud83d\ude00)"), "\ufffd\U0001f600");
    EXPECT_EQ(key(R"(\ude00b)"), "\ufffdb");
    EXPECT_EQ(key(R"(\ud83d)"), "\ufffd");
}

TEST(EngineInstallJson, AppendsInTheFilesOwnIndentation) {
    const std::string before = "{\n    \"mcpServers\": {\n        \"other\": {}\n    }\n}\n";
    EXPECT_EQ(inserted(before, {"mcpServers"}),
              "{\n    \"mcpServers\": {\n        \"other\": {},\n        \"ulsp\": {\n"
              "            \"command\": \"/opt/ulsp\",\n"
              "            \"args\": [\"serve\", \"--mcp\"]\n        }\n    }\n}\n");
}

TEST(EngineInstallJson, CreatesAMissingContainerAndAnEmptyFile) {
    EXPECT_EQ(inserted("", {"servers"}),
              "{\n  \"servers\": {\n    \"ulsp\": {\n      \"command\": \"/opt/ulsp\",\n"
              "      \"args\": [\"serve\", \"--mcp\"]\n    }\n  }\n}\n");
    EXPECT_EQ(inserted("{\n\t\"theme\": \"dark\"\n}", {"context_servers"}),
              "{\n\t\"theme\": \"dark\",\n\t\"context_servers\": {\n\t\t\"ulsp\": {\n"
              "\t\t\t\"command\": \"/opt/ulsp\",\n\t\t\t\"args\": [\"serve\", \"--mcp\"]\n"
              "\t\t}\n\t}\n}");
}

TEST(EngineInstallJson, InsertThenRemoveIsByteIdentical) {
    // Comments, trailing commas, odd spacing, CRLF, an inline object, nesting.
    const std::array<std::string, 7> shapes{
        "{}",
        "{\n  \"mcpServers\": {}\n}\n",
        "{\n  // a comment\n  \"a\": [1, 2, {\"b\": null}],\n  /* block */ \"c\": true,\n}\n",
        "{\r\n  \"mcpServers\": {\r\n    \"x\": {\"command\": \"y\"}\r\n  }\r\n}\r\n",
        "{\"mcpServers\": {\"x\": 1}}",
        "{\n  \"z\": \"\\\"quoted\\\" \\\\ value\",\n  \"mcpServers\": {\n    \"x\": {}\n  }\n}",
        "  \n{ \"k\" : 1 }  \n",
    };
    for (const std::string& before : shapes) {
        const std::string after = inserted(before, {"mcpServers"});
        ASSERT_NE(after, before);
        std::string back = removed(after, {"mcpServers"});
        // A container install created is removed by the installer once empty.
        if (before.find("mcpServers") == std::string::npos) {
            back = remove_member(back, {}, "mcpServers").value();
        }
        EXPECT_EQ(back, before);
    }
}

TEST(EngineInstallJson, RemovesAFirstOrMiddleMemberCleanly) {
    const std::string text = "{\n  \"ulsp\": 1,\n  \"b\": 2\n}";
    EXPECT_EQ(removed(text, {}), "{\n  \"b\": 2\n}");
    EXPECT_EQ(removed("{\"a\": 1, \"ulsp\": 2, \"b\": 3}", {}), "{\"a\": 1, \"b\": 3}");
    EXPECT_EQ(removed("{\"a\": 1}", {}), "{\"a\": 1}"); // absent: unchanged
}

// A comment is the user's, whichever side of the entry it is on, and what is left parses.
TEST(EngineInstallJson, RemovingAMemberKeepsEveryComment) {
    struct Case {
        std::string before;
        std::string after;
    };

    const std::vector<Case> cases{
        {"{\n  \"ulsp\": 1, // mine\n  \"b\": 2\n}", "{\n  // mine\n  \"b\": 2\n}"},
        {"{\n  \"ulsp\": 1,\n  // of b\n  \"b\": 2\n}", "{\n  // of b\n  \"b\": 2\n}"},
        {"{\n  \"a\": 1, // of a, too\n  \"ulsp\": 2\n}", "{\n  \"a\": 1 // of a, too\n}"},
        {"{\n  \"a\": 1, // of a\n  \"ulsp\": 2,\n  \"b\": 3\n}",
         "{\n  \"a\": 1, // of a\n  \"b\": 3\n}"},
        {"{\n  \"a\": 1,\n  \"ulsp\": 2, // mine\n  \"b\": 3\n}",
         "{\n  \"a\": 1, // mine\n  \"b\": 3\n}"},
        {"{\n  \"a\": 1,\n  \"ulsp\": 2 // last\n}", "{\n  \"a\": 1 // last\n}"},
        {"{\r\n  // of it\r\n  \"ulsp\": 2,\r\n}", "{\r\n  // of it\r\n}"},
        {"{ \"ulsp\": 1 /* a, b */ , }", "{ /* a, b */  }"},
        {"{\"a\": 1, /* x */ \"ulsp\": 2}", "{\"a\": 1 /* x */ }"},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(removed(c.before, {}), c.after) << c.before;
        EXPECT_FALSE(ulsp::install::has_member(removed(c.before, {}), {}, "ulsp").value());
    }
    const std::string commented = "{ // nothing yet\n}\n";
    EXPECT_EQ(removed(inserted(commented, {}), {}), commented);
}

TEST(EngineInstallJson, RefusesAnExistingEntryAndMalformedFiles) {
    const auto twice = insert_member(R"({"ulsp": 1})", {}, "ulsp", kValue);
    ASSERT_FALSE(twice);
    EXPECT_NE(std::string(twice.error().what()).find("already configured"), std::string::npos);
    for (const char* bad :
         {"[1, 2]", "{\"a\": }", "{\"a\" 1}", "{\"a\": 1", "{/* open", "{\"a\": \"x"}) {
        EXPECT_FALSE(insert_member(bad, kServers, "ulsp", kValue)) << bad;
    }
    const auto line = insert_member("{\n  \"a\": 1,\n  \"b\" 2\n}", {}, "ulsp", kValue);
    ASSERT_FALSE(line);
    EXPECT_NE(std::string(line.error().what()).find("line 3"), std::string::npos);
    EXPECT_FALSE(insert_member(R"({"mcpServers": []})", kServers, "ulsp", kValue));
}

TEST(EngineInstallJson, QuotesPathsWithBackslashesAndQuotes) {
    EXPECT_EQ(ulsp::install::json_quote("C:\\bin\\\"u\".exe"), "\"C:\\\\bin\\\\\\\"u\\\".exe\"");
}

TEST(EngineInstallJson, AnswersMembershipQuestions) {
    const std::string text = R"({"mcpServers": {"ulsp": {}}, "empty": {}})";
    EXPECT_TRUE(
        ulsp::install::has_member(text, std::vector<std::string>{"mcpServers"}, "ulsp").value());
    EXPECT_FALSE(ulsp::install::has_member(text, std::vector<std::string>{"nope"}, "ulsp").value());
    EXPECT_TRUE(ulsp::install::is_empty_object(text, std::vector<std::string>{"empty"}).value());
    EXPECT_FALSE(
        ulsp::install::is_empty_object(text, std::vector<std::string>{"mcpServers"}).value());
}

TEST(EngineInstallBlock, AppendThenRemoveIsByteIdentical) {
    const auto markers = ulsp::install::toml_markers("codex");
    for (const std::string before : {"", "model = \"x\"\n", "a = 1\n\n# trailing\n"}) {
        const auto after = ulsp::install::append_block(before, markers, "[mcp_servers.ulsp]\n");
        ASSERT_TRUE(after);
        EXPECT_NE(after.value().find("ulsp uninstall --client codex"), std::string::npos);
        EXPECT_EQ(ulsp::install::remove_block(after.value(), markers).value(), before);
    }
}

TEST(EngineInstallBlock, RefusesADuplicateAndAnUnterminatedBlock) {
    const auto markers = ulsp::install::markdown_markers("claude");
    const auto once = ulsp::install::append_block("", markers, "x\n").value();
    EXPECT_FALSE(ulsp::install::append_block(once, markers, "x\n"));
    EXPECT_FALSE(ulsp::install::remove_block(markers.begin + "\nno end\n", markers));
    EXPECT_EQ(ulsp::install::remove_block("untouched\n", markers).value(), "untouched\n");
}

TEST(EngineInstallDiff, OneHunkWithContext) {
    const std::string before = "1\n2\n3\n4\n5\n6\n7\n8\n";
    const std::string after = "1\n2\n3\n4\nnew\n5\n6\n7\n8\n";
    EXPECT_EQ(ulsp::install::unified_diff("f", before, after),
              "--- f\n+++ f\n@@ -2,6 +2,7 @@\n 2\n 3\n 4\n+new\n 5\n 6\n 7\n");
    EXPECT_EQ(ulsp::install::unified_diff("f", "same", "same"), "");
    EXPECT_EQ(ulsp::install::unified_diff("f", "", "a\n"), "--- f\n+++ f\n@@ -0,0 +1,1 @@\n+a\n");
}

} // namespace
