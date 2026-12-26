// What an `edit_symbol` takes, and what it leaves alone. A definition goes with what belongs
// to it (its decorators, attributes, template head, `export` and doc comment), and never with
// another one: where it shares a line or a statement, its own part is cut, or the edit is
// refused and names what it would have taken along. The extents themselves, language by
// language: tests/analysis/def_extents_test.cpp.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

class EngineMcpEditExtent : public ulsp::test::McpFixture {
protected:
    /// `path` holding `text`, the one file of the repository that matters.
    void serve(const std::string& path, const std::string& text) {
        path_ = path;
        spit(repo() / path, text);
        start();
    }

    ToolCall edit(const std::string& handle, const std::string& op, const std::string& text = {},
                  bool apply = true) {
        return call("edit_symbol",
                    R"({"handle":)" + ulsp::render::quote(handle) + R"(,"op":")" + op + "\"" +
                        (text.empty() ? "" : R"(,"text":)" + ulsp::render::quote(text)) +
                        (apply ? R"(,"apply":true})" : "}"));
    }

    /// What was written is indexed: another edit can follow.
    void settled() {
        events_->add(repo(), path_);
        warm();
    }

    std::string now() const { return slurp(repo() / path_); }

    /// Applied, and the file is `expected`.
    void becomes(const ToolCall& r, std::string_view expected) const {
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
        EXPECT_EQ(now(), expected);
    }

    /// Refused with `why` in the answer, and the file is what it was.
    void refuses(const ToolCall& r, std::string_view why, std::string_view original) const {
        EXPECT_FALSE(r.is_error) << r.text;
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find(why), std::string::npos) << r.text;
        EXPECT_NE(r.text.find("nothing was written"), std::string::npos) << r.text;
        EXPECT_EQ(now(), original);
    }

private:
    std::string path_;
};

constexpr std::string_view kShared =
    "export const left = 1, right = 2;\n"
    "export enum Hue { Red, Green, Blue }\n"
    "export function aa() { return 1 } export function bb() { return 2 }\n"
    "export class Box { one() { return 1 } two() { return 2 } }\n"
    "export function first() {\n  return 1;\n} export function second() {\n  return 2;\n}\n";

TEST_F(EngineMcpEditExtent, ADeleteOnASharedLineTakesItsOwnPartAlone) {
    serve("web/shared.ts", std::string(kShared));
    std::string expected(kShared);
    const auto cut = [&](const std::string& handle, std::string_view part) {
        expected.erase(expected.find(part), part.size());
        becomes(edit(handle, "delete"), expected);
        settled();
    };
    cut("left", "left = 1, ");
    cut("Hue.Green", "Green, ");
    cut("Hue.Blue", ", Blue");
    cut("aa", "export function aa() { return 1 } ");
    cut("Box.two", " two() { return 2 }");
    cut("first", "export function first() {\n  return 1;\n} ");
}

TEST_F(EngineMcpEditExtent, ADeleteThatWouldTakeAnotherDefinitionIsRefusedAndNamesIt) {
    const std::string text = "import { read } from './read';\n\n"
                             "export const { low, ...others } = read();\n";
    serve("web/bounds.ts", text);
    refuses(edit("low", "delete"), "others (web/bounds.ts:3)", text);
    const auto preview = edit("low", "delete", {}, false);
    EXPECT_TRUE(preview.text.starts_with("status: refused\n")) << preview.text;
}

TEST_F(EngineMcpEditExtent, ADecoratorGoesWithItsFunction) {
    serve("pkg/caches.py", "import functools\n\n\n@functools.cache\ndef cached():\n    return 1\n"
                           "\n\ndef plain():\n    return 2\n");
    becomes(edit("cached", "delete"), "import functools\n\n\n\n\ndef plain():\n    return 2\n");
}

TEST_F(EngineMcpEditExtent, AnInsertionStandsBeforeWhatBelongsToTheDefinition) {
    serve("src/points.rs", "/// A point.\n#[derive(Debug)]\npub struct Point {\n    x: i32,\n}\n");
    becomes(
        edit("Point", "insert_before", "pub struct Raw;\n\n"),
        "pub struct Raw;\n\n/// A point.\n#[derive(Debug)]\npub struct Point {\n    x: i32,\n}\n");
}

TEST_F(EngineMcpEditExtent, AnInsertionOnASharedLineSplitsIt) {
    serve("web/line.ts", "export function aa() { return 1 } export function bb() { return 2 }\n");
    becomes(edit("aa", "insert_after", "export function mid() { return 3 }"),
            "export function aa() { return 1 }\nexport function mid() { return 3 }\n"
            "export function bb() { return 2 }\n");
}

// `:side` is the definition; what stands before it on its line is no statement of its own.
TEST_F(EngineMcpEditExtent, AnInsertionNeverSplitsAStatement) {
    serve("lib/shape.rb", "class Shape\n  attr_reader :side, :label\nend\n");
    becomes(edit("side", "insert_before", "  attr_reader :area"),
            "class Shape\n  attr_reader :area\n  attr_reader :side, :label\nend\n");
    settled();
    becomes(edit("side", "insert_after", "  attr_reader :name"),
            "class Shape\n  attr_reader :area\n  attr_reader :side, :label\n"
            "  attr_reader :name\nend\n");
}

TEST_F(EngineMcpEditExtent, AReplacementKeepsTheHeadItDoesNotBring) {
    serve("web/kept.ts", "/** Says it. */\nexport function say() {\n  return 1;\n}\n");
    becomes(edit("say", "replace_body", "export function say() {\n  return 2;\n}"),
            "/** Says it. */\nexport function say() {\n  return 2;\n}\n");
}

TEST_F(EngineMcpEditExtent, AReplacementThatBringsADecoratorReplacesTheOneThere) {
    serve("pkg/deco.py", "import functools\n\n\n# Kept.\n@functools.cache\ndef cached():\n"
                         "    return 1\n");
    becomes(edit("cached", "replace_body",
                 "@functools.lru_cache(maxsize=1)\ndef cached():\n    return 2"),
            "import functools\n\n\n# Kept.\n@functools.lru_cache(maxsize=1)\ndef cached():\n"
            "    return 2\n");
}

TEST_F(EngineMcpEditExtent, AReplacementThatSwallowsTheNextDefinitionIsRefused) {
    const std::string text = "export function a1() {}\nexport function b1() {} /* end */\n";
    serve("web/open.ts", text);
    refuses(edit("a1", "replace_body", "function a1() {} /* never closed"), "b1 (web/open.ts:2)",
            text);
}

// The tree of a Vue file has its script for one text: the errors in it are the script's.
TEST_F(EngineMcpEditExtent, AnEditThatBreaksAnEmbeddedScriptIsRefused) {
    const std::string text = "<template><p/></template>\n<script>\nfunction one() {\n  return 1;\n}"
                             "\nfunction two() {}\n</script>\n";
    serve("web/Card.vue", text);
    refuses(edit("one", "replace_body", "function one() { return (1; }"), "parse error", text);
}

TEST_F(EngineMcpEditExtent, AnEditOfAFileWithCrlfWritesCrlf) {
    serve("pkg/dos.py", "def one():\r\n    return 1\r\n\r\n\r\ndef two():\r\n    return 2\r\n");
    becomes(edit("one", "insert_after", "\n\ndef mid():\n    return 9"),
            "def one():\r\n    return 1\r\n\r\n\r\ndef mid():\r\n    return 9\r\n"
            "\r\n\r\ndef two():\r\n    return 2\r\n");
}

} // namespace
