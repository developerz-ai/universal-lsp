// A test that a runner knows by a text is a definition by that text (TestKind::titled).
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;

/// "kind qualified.name" of each definition; one that is a test by its title has a `!`.
std::vector<std::string> definitions(std::string_view language, const std::string& source) {
    const auto facts = test::extract(language, source);
    const auto titles = extract::titled_tests(facts);
    std::vector<std::string> out;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        out.push_back(std::string(extract::to_string(facts.defs.kind[d])) + " " +
                      std::string(facts.str(facts.defs.qualified_name[d])) +
                      (std::ranges::binary_search(titles, d) ? "!" : ""));
    }
    return out;
}

using Defs = std::vector<std::string>;

TEST(TestTitles, ATestIsAFunctionCalledByItsTitle) {
    EXPECT_EQ(definitions("javascript", "describe('till', () => {\n  it('opens', () => {});\n"
                                        "  it.skip(\"shuts \\\"late\\\"\", () => {});\n});\n"),
              (Defs{"function opens!", "function shuts \\\"late\\\"!"}));
    EXPECT_EQ(definitions("elixir", "defmodule TillTest do\n  test \"opens\" do\n    :ok\n  end\n"
                                    "end\n"),
              (Defs{"module TillTest", "function TillTest.opens!"}));
    EXPECT_EQ(definitions("cpp", "TEST_F(Till, Opens) {}\nTEST(Till, Shuts) {}\nint run() {}\n"),
              (Defs{"function Till.Opens!", "function Till.Shuts!", "function run"}));
    EXPECT_EQ(definitions("scala", "class TillSuite extends FunSuite {\n"
                                   "  test(\"opens\") { open() }\n}\n"),
              (Defs{"class TillSuite", "method TillSuite.opens!"}));
}

TEST(TestTitles, ACallOfTheFilesOwnFunctionIsNone) {
    EXPECT_EQ(definitions("typescript", "async function test(preset: string) {}\n"
                                        "export async function run() { await test('dev'); }\n"),
              (Defs{"function test", "function run"}));
    EXPECT_EQ(definitions("typescript", "import { test } from './fixtures';\n"
                                        "test('opens', async () => {});\n"),
              Defs{"function opens!"});
}

// Node's own runner, the way of CommonJS: what a `require` gives is no function of this file.
TEST(TestTitles, ACallOfWhatIsRequiredIsATest) {
    for (const std::string_view language : {"javascript", "typescript"}) {
        for (const std::string from :
             {"const test = require('node:test');", "const { test } = require('node:test');",
              "var test = require('node:test');", "const { test } = await import('node:test');",
              "const { test, mock } = require('node:test');"}) {
            EXPECT_EQ(definitions(language, from + "\ntest('opens', () => {});\n"),
                      Defs{"function opens!"})
                << language << ": " << from;
        }
        EXPECT_EQ(definitions(language, "const { test } = make();\ntest('opens', () => {});\n"),
                  Defs{"constant test"})
            << language;
    }
}

TEST(TestTitles, ATestThatIsADefinitionAlreadyKeepsItsName) {
    EXPECT_EQ(definitions("python", "def test_opens(): ...\n"), Defs{"function test_opens"});
    EXPECT_EQ(definitions("rust", "#[test]\nfn opens() {}\n"), Defs{"function opens"});
}

/// tokio writes `#[cfg_attr(miri, ignore)] // No epoll in miri.` below `#[tokio::test]`.
TEST(TestMarks, MayHaveOtherAttributesAndCommentsBehindThem) {
    const auto tests = [](const std::string& marks) {
        return test::extract("rust", marks + "fn opens() {}\n").tests.size();
    };
    for (const std::string marks :
         {"#[test]\n", "#[test] // flaky\n", "#[bench]\n/// Says what.\n/// And how.\n",
          "#[tokio::test]\n#[cfg_attr(miri, ignore)] // No epoll in miri.\n",
          "#[rstest]\n#[case(1)] /* one */\n#[case(2)] // two\n"}) {
        EXPECT_EQ(tests(marks), 1U) << marks;
    }
    for (const std::string marks : {"", "// #[test]\n", "#[inline]\n", "#[tested]\n"}) {
        EXPECT_EQ(tests(marks), 0U) << marks;
    }
    EXPECT_EQ(tests("#[test]\nfn first() {}\n"), 1U);
}

} // namespace
