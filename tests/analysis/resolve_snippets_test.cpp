// Code in a document's fences: each snippet is of its own language, whose names mean
// nothing in another's, and no document is part of the program beside it.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;

/// The edges but for `contains`, each as "from -> to", " ?" after an uncertain one.
std::vector<std::string> edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::vector<std::string> out;
    for (const std::string& e : g.dump_edges()) {
        const auto kind = e.find(" -");
        const auto to = e.find("-> ");
        if (e.find(" -contains[") == std::string::npos) {
            out.push_back(e.substr(0, kind) + " -> " + e.substr(to + 3) +
                          (e.find("_candidate[") == std::string::npos ? "" : " ?"));
        }
    }
    return out;
}

constexpr std::string_view guide = "# Guide\n\n"
                                   "```go\n"
                                   "func abs(x int) int { return x }\n"
                                   "func limit(x int) int { return abs(x) }\n"
                                   "```\n\n"
                                   "```python\n"
                                   "def rank(x):\n    return abs(x)\n"
                                   "\n\ndef user():\n    return rank(1)\n"
                                   "```\n";

TEST(ResolveSnippets, ANameIsOfTheLanguageItIsWrittenIn) {
    EXPECT_EQ(edges({{"docs/guide.md", std::string(guide)}}),
              (std::vector<std::string>{"docs/guide.md:limit -> docs/guide.md:abs",
                                        "docs/guide.md:user -> docs/guide.md:rank"}))
        << "Python's `abs` is not the Go snippet's";
}

// The same example in several languages, one tab each: none of them is in doubt.
TEST(ResolveSnippets, ASecondLanguagesNamesakeIsNoCandidate) {
    const std::string tabs = "```ts\nfunction load() {}\nfunction run() { load() }\n```\n\n"
                             "```python\ndef load(): pass\n\ndef go(): load()\n```\n";
    for (const auto& e : edges({{"a.md", tabs}})) {
        EXPECT_EQ(e.find('?'), std::string::npos) << e;
    }
    EXPECT_EQ(edges({{"a.md", tabs}}).size(), 2U);
}

TEST(ResolveSnippets, ADocumentIsNoPartOfAnother) {
    const Files files{
        {"docs/guide.md", std::string(guide)},
        {"docs/other.md", "```python\nclass Pool:\n    def drain(self): pass\n```\n"},
        {"docs/third.md", "```python\ndef stop(pool):\n    pool.drain()\n    rank(2)\n```\n"},
        {"src/a.py", "def one(x):\n    return abs(x) + rank(x)\n"},
        {"src/a.go", "package a\n\nfunc three(x int) int { return abs(x) }\n"},
    };
    std::vector<std::string> across; // from one file to another
    for (const auto& e : edges(files)) {
        if (e.find("-> " + e.substr(0, e.find(':'))) == std::string::npos) {
            across.push_back(e);
        }
    }
    // The only method called that, on a value nothing is known of: it may be meant. A bare
    // name is another document's in none, and a program uses no example.
    EXPECT_EQ(across,
              (std::vector<std::string>{"docs/third.md:stop -> docs/other.md:Pool.drain ?"}));
}

TEST(ResolveSnippets, AFactsFileKnowsWhereEachLanguageIs) {
    const auto& registry = parse::LanguageRegistry::builtin();
    const auto facts = extract::extract_file_facts(*registry.find("markdown"), guide,
                                                   {.registry = &registry,
                                                    .stop = {},
                                                    .scratch = std::pmr::get_default_resource(),
                                                    .skip = {}})
                           .value();
    const auto at = [&](std::string_view text) {
        return facts.language_at(static_cast<std::uint32_t>(guide.find(text)));
    };
    EXPECT_EQ(at("# Guide"), "markdown");
    EXPECT_EQ(at("func abs"), "go");
    EXPECT_EQ(at("def rank"), "python");
    EXPECT_EQ(facts.language_at(static_cast<std::uint32_t>(guide.size())), "markdown");
}

} // namespace
