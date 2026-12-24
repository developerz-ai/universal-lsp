// Pages: every item is on one of them, whatever cut the page, and a page is of the
// question that was asked. A list that ends early without saying how to go on reads as
// the whole list.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

constexpr std::size_t most_chars = ulsp::render::max_budget_chars;

class EngineMcpPaging : public ulsp::test::McpFixture {
protected:
    /// Asks, then follows every `next:` of the same tool to the end. The lines of all pages.
    std::vector<std::string> lines_of_all(const std::string& tool, std::string arguments) {
        std::vector<std::string> out;
        for (int pages = 0; pages < 50; ++pages) {
            const ToolCall page = call(tool, arguments);
            EXPECT_FALSE(page.is_error) << page.text;
            EXPECT_LE(page.text.size(), most_chars);
            for (std::size_t at = 0; at < page.text.size();) {
                const auto line = page.text.substr(at, page.text.find('\n', at) - at);
                at += line.size() + 1;
                out.push_back(line);
            }
            const auto next = page.next();
            const auto more = std::ranges::find_if(next, [&](const auto& one) {
                return one.tool == tool && one.arguments.find("\"cursor\"") != std::string::npos;
            });
            if (more == next.end()) {
                return out;
            }
            arguments = more->arguments;
        }
        ADD_FAILURE() << tool << " never ends";
        return out;
    }

    static std::size_t having(const std::vector<std::string>& lines, const std::string& text) {
        return static_cast<std::size_t>(std::ranges::count_if(
            lines, [&](const auto& line) { return line.find(text) != std::string::npos; }));
    }

    /// `prefix` and 3 digits, on exactly one line each.
    static void expect_each_once(const std::vector<std::string>& lines, const std::string& prefix,
                                 int count) {
        for (int i = 0; i < count; ++i) {
            const std::string name = prefix + std::to_string(100 + i) + " ";
            EXPECT_EQ(having(lines, name), 1U) << name;
        }
    }
};

TEST_F(EngineMcpPaging, APageOfASearchKeepsItsFilters) {
    std::string text;
    for (int i = 0; i < 30; ++i) {
        text += "class Widget" + std::to_string(100 + i) + ":\n    pass\n\n\ndef widget_" +
                std::to_string(100 + i) + "():\n    pass\n\n\n";
    }
    spit(repo() / "ui/widgets.py", text);
    start();
    const auto lines =
        lines_of_all("search", R"({"query":"widget","kind":"class","path":"ui/","limit":10})");
    expect_each_once(lines, "class Widget", 30);
    EXPECT_EQ(having(lines, " function "), 0U);
}

// The filters saw the best 500 of what matched: three that match were "not found".
TEST_F(EngineMcpPaging, AFilterChoosesAmongEveryMatch) {
    std::string text;
    for (int i = 0; i < 600; ++i) {
        text += "def grab_" + std::to_string(100 + i) + "():\n    pass\n\n\n";
    }
    spit(repo() / "a/many.py", text);
    spit(repo() / "z/last.py", "def grab_late():\n    pass\n\n\ndef grab_later():\n    pass\n\n\n"
                               "class Grabber:\n    pass\n");
    start();
    const auto here = [&](const std::string& path) {
        return call("search", R"({"query":"grab","kind":"function","path":")" + path + R"("})");
    };
    for (const std::string path : {"z/", "z", "./z/", "z/last.py"}) {
        const auto r = here(path);
        EXPECT_TRUE(
            r.text.starts_with("status: ok\nsummary: 2 matches for \"grab\"; showing 1-2\n"))
            << path << "\n"
            << r.text;
        EXPECT_NE(r.text.find("grab_late z/last.py:1"), std::string::npos) << r.text;
    }
    EXPECT_NE(call("search", R"({"query":"grab"})").text.find("603 matches for"),
              std::string::npos);
    for (const std::string path : {"z/la", "zz", "../z"}) { // no part of a name, no typo
        const auto r = here(path);
        EXPECT_TRUE(r.is_error) << r.text;
        EXPECT_NE(r.text.find("'" + path + "'"), std::string::npos) << r.text;
    }
    // One of several repositories may well lack it.
    EXPECT_FALSE(call("search", R"({"query":"grab","path":"zz","federated":true})").is_error);
}

// It said 500 and showed 161: "page or narrow", of a tool that has no pages.
TEST_F(EngineMcpPaging, AMatchThatIsCountedIsListed) {
    std::string text;
    for (int i = 0; i < 700; ++i) {
        text += "wide_call(" + std::to_string(100 + i) + ")\n";
    }
    spit(repo() / "a/wide.py", text);
    spit(repo() / "b/wide.py", text);
    start();
    const auto r =
        call("structural_search", R"x({"pattern":"wide_call($X)","lang":"python","limit":500})x");
    EXPECT_LE(r.text.size(), most_chars);
    EXPECT_EQ(r.text.find("[truncated"), std::string::npos) << r.text;
    std::size_t listed = 0;
    for (auto at = r.text.find("$X = "); at != std::string::npos;
         at = r.text.find("$X = ", at + 1)) {
        ++listed;
    }
    EXPECT_GT(listed, 100U);
    EXPECT_LT(listed, 500U);
    EXPECT_NE(r.text.find("summary: " + std::to_string(listed) +
                          " matches listed in 1 file (the answer is full after 1 of "),
              std::string::npos)
        << r.text.substr(0, 300);
    const auto wrong = call("structural_search",
                            R"x({"pattern":"wide_call($X)","lang":"python","paths":["b","c"]})x");
    EXPECT_TRUE(wrong.is_error) << wrong.text;
    EXPECT_NE(wrong.text.find("no indexed file is at 'c'"), std::string::npos) << wrong.text;
}

TEST_F(EngineMcpPaging, WhatTheSizeCapCutsIsOnTheNextPage) {
    start();
    const auto epoch = [&] {
        const auto text = call("search", R"({"query":"serve"})").text;
        const auto at = text.find("index: epoch ") + 13;
        return text.substr(at, text.find(' ', at) - at);
    };
    const std::string before = epoch();
    // 200 changes a page, of about 200 characters: 40,000, and an answer holds 24,000.
    const std::string longer(150, 'x');
    std::string text;
    for (int i = 0; i < 600; ++i) {
        text += "def f_" + longer + std::to_string(100 + i) + "():\n    pass\n\n\n";
    }
    write_file("many.py", text);
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto lines = lines_of_all("changes_since", R"({"epoch":)" + before + "}");
    expect_each_once(lines, longer, 600);
}

TEST_F(EngineMcpPaging, EveryCallerIsOnOnePage) {
    const std::string longer(120, 'y');
    std::string text = "def target():\n    pass\n\n\n";
    for (int i = 0; i < 300; ++i) {
        text += "def g_" + longer + std::to_string(100 + i) + "():\n    target()\n\n\n";
    }
    spit(repo() / "callers.py", text);
    start();
    const auto lines = lines_of_all("relations", R"({"handle":"target","limit":200})");
    expect_each_once(lines, longer, 300);
}

// The most `impact` lists in an answer is what an answer holds: the lines of a page are cut
// by the size before the limit, and the next begins there.
TEST_F(EngineMcpPaging, EveryDependentIsOnOnePage) {
    const std::string longer(120, 'z');
    std::string text = "def target():\n    pass\n\n\n";
    for (int i = 0; i < 300; ++i) {
        text += "def h_" + longer + std::to_string(100 + i) + "():\n    target()\n\n\n";
    }
    spit(repo() / "callers.py", text);
    start();
    const auto lines = lines_of_all("impact", R"({"handles":["target"],"limit":200})");
    expect_each_once(lines, longer, 300);
}

// A change in as many files as fill an answer: the list starts on the page after.
TEST_F(EngineMcpPaging, AVerdictThatFillsAnAnswerHidesNoDependent) {
    const std::string longer(150, 'd');
    spit(repo() / "core.py", "def target():\n    pass\n");
    for (int i = 0; i < 100; ++i) {
        const std::string number = std::to_string(100 + i);
        spit(repo() / (longer + number + ".py"),
             "from core import target\n\n\ndef user_" + number + "():\n    target()\n");
    }
    start();
    const auto lines = lines_of_all("impact", R"({"handles":["target"]})");
    expect_each_once(lines, "function user_", 100);
}

TEST_F(EngineMcpPaging, ACursorNobodyIssuedIsRefused) {
    start();
    for (const std::string cursor :
         {"p99999999999999999999999999", "p-1", "p1x", "p", "1", "page2"}) {
        const auto r = call("search", R"({"query":"serve","cursor":")" + cursor + R"("})");
        EXPECT_TRUE(r.is_error) << cursor << "\n" << r.text;
        EXPECT_NE(r.text.find("is not one this server issued"), std::string::npos) << r.text;
    }
}

} // namespace
