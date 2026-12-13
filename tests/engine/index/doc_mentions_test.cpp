// "Which docs name X" parses only what can name X, and still answers exactly
// what a scan of every span of every Markdown file answers.
#include "engine/index/doc_mentions.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <limits>

namespace ulsp::test {
namespace {

using indexer::DocMention;
using indexer::DocMentions;
using indexer::Row;

using Rows = std::vector<Row>;

constexpr std::size_t no_limit = std::numeric_limits<std::size_t>::max();

class DocMentionScan : public IndexFixture {
protected:
    const indexer::IndexSnapshot& index() {
        index_ = open();
        snap_ = index_->settle().snapshot;
        return *snap_;
    }

    /// `n` Markdown files, each with a heading, a prose block and a span block.
    void unrelated_docs(int n) {
        for (int i = 0; i < n; ++i) {
            spit(repo() / ("docs/z" + std::to_string(i) + ".md"),
                 "# Page\n\nPlain prose.\n\nUse `something_else` here.\n");
        }
    }

    Rows rows(std::string_view spec) const { return indexer::resolve_symbol(*snap_, spec); }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

std::vector<std::string> lines(const std::vector<DocMention>& mentions) {
    std::vector<std::string> out;
    for (const auto& m : mentions) {
        out.push_back(m.path + ":" + std::to_string(m.line) + "@" + m.section);
    }
    return out;
}

/// The naming rule of doc_mentions.hpp, written out a second time.
std::string reference(std::string text) {
    if (!text.empty() && text.back() == ')') {
        text.resize(std::min(text.size(), text.find('(')));
    }
    for (std::size_t at = 0; (at = text.find("::", at)) != std::string::npos;) {
        text.replace(at, 2, ".");
    }
    std::replace(text.begin(), text.end(), '#', '.');
    return text;
}

/// The answer from every span of `docs`: what doc_mentions must equal.
std::vector<std::string> from_all(const indexer::DocSpans& docs, const indexer::IndexSnapshot& snap,
                                  Row row, std::size_t limit) {
    const std::string name(snap.symbols().name(row));
    const std::string qualified = reference(std::string(snap.symbols().qualified_name(row)));
    std::vector<DocMention> out;
    for (const auto& [path, spans] : docs.files) {
        for (const auto& span : spans) {
            const std::string s = reference(span.text);
            if (out.size() < limit &&
                (s == name || s == qualified || s.ends_with("." + qualified))) {
                out.push_back({path, span.line, span.section});
            }
        }
    }
    return lines(out);
}

TEST_F(DocMentionScan, ParsesOnlyTheFilesAndBlocksThatHoldTheName) {
    unrelated_docs(40);
    spit(repo() / "docs/guide.md",
         "# Guide\n\nNothing here.\n\nSee `other`.\n\n"
         "The word parseConfig, no span.\n\nNor parseConfig in `it`.\n\nCall `parseConfig()`.\n");
    const auto& snap = index();
    const auto found = indexer::doc_mentions(snap, repo(), rows("parseConfig"), 5);
    EXPECT_EQ(lines(found.rows.at(0)), std::vector<std::string>{"docs/guide.md:11@# Guide"});
    EXPECT_EQ(found.scan.files, 1U) << "40 files never say parseConfig";
    EXPECT_EQ(found.scan.blocks, 1U) << "one block has the name where a span can end";

    const auto absent = indexer::doc_mentions(snap, repo(), rows("defaults"), 5);
    EXPECT_TRUE(absent.rows.at(0).empty());
    EXPECT_TRUE(absent.complete);
    EXPECT_EQ(absent.scan.files, 0U);
}

TEST_F(DocMentionScan, StopsOnceEveryRowHasItsLimit) {
    for (int i = 0; i < 40; ++i) {
        spit(repo() / ("docs/n" + std::to_string(i) + ".md"), "Call `parseConfig()`.\n\n"
                                                              "```ts\nparseConfig(a);\n```\n");
        spit(repo() / "docs/code.md", "Run `this`:\n\n```ts\nconst c = parseConfig(path);\n```\n");
    }
    const auto& snap = index();
    const auto found = indexer::doc_mentions(snap, repo(), rows("parseConfig"), 5);
    EXPECT_EQ(found.rows.at(0).size(), 5U);
    EXPECT_EQ(found.scan.files, 5U);

    int asked = 0;
    const auto late =
        indexer::doc_mentions(snap, repo(), rows("parseConfig"), 5, [&] { return ++asked > 10; });
    EXPECT_EQ(late.rows.at(0).size(), 5U);
    EXPECT_TRUE(late.complete) << "a deadline after the last mention wanted loses nothing";

    const auto none = indexer::doc_mentions(snap, repo(), Rows{}, 5);
    EXPECT_TRUE(none.rows.empty());
    EXPECT_EQ(none.scan.files, 0U);
}

TEST_F(DocMentionScan, AFullLoadSkipsTheInlineGrammarWhereThereIsNoBacktick) {
    const auto before = indexer::load_doc_spans(index(), repo()).scan;
    unrelated_docs(10);
    spit(repo() / "docs/plain.md", "# Plain\n\nNo code at all.\n\nStill none.\n");
    const auto docs = indexer::load_doc_spans(index(), repo());
    EXPECT_EQ(docs.scan.blocks - before.blocks, 10U) << "a heading and a plain block cost nothing";
    EXPECT_EQ(docs.scan.files - before.files, 10U) << "plain.md has no backtick to parse for";
    EXPECT_TRUE(std::any_of(docs.files.begin(), docs.files.end(),
                            [](const auto& f) { return f.first == "docs/plain.md"; }));
}

class DocMentionEquivalence : public DocMentionScan {
protected:
    void SetUp() override {
        spit(repo() / "lib/money.hpp",
             "namespace bank {\nstruct Money {\n    int get() const { return 1; }\n"
             "    int get(int scale) const { return scale; }\n};\n"
             "struct Purse {\n    int get() const { return 2; }\n};\n}\n");
        spit(repo() / "lib/coin.rb", "class Coin\n  def ==(other)\n    true\n  end\n\n"
                                     "  def [](i)\n    i\n  end\n\n"
                                     "  def empty?\n    false\n  end\n\n"
                                     "  def value=(v)\n    @v = v\n  end\nend\n");
        spit(repo() / "lib/vec.scala", "class Vec {\n  def `odd name`(): Int = 1\n}\n");
        spit(repo() / "lib/box.js", "export class Box {\n  $el() { return 2; }\n}\n"
                                    "export function $() { return 3; }\n");
        spit(repo() / "lib/names.py", "def größe():\n    return 1\n\n\ndef _():\n    return 2\n");
        spit(repo() / "docs/a.md",
             "Intro `get` and `Money::get()`.\r\n\r\n# Selling `Money`\r\n\r\n"
             "Use `Coin#==`, `==`, `Coin::==(other)`, `[]`, `Coin#[](1)`, `empty?`,\r\n"
             "`Coin#empty?()`, `value=`, `Coin.value=(2)`, `$`, `$()`, `Box.$el()`, `el`.\r\n\r\n"
             "Odd: `` `odd name` ``, `` Vec.`odd\r\nname` `` and `odd name`.\r\n\r\n"
             "Split `\r\nbank::Money` and `bank::Money\r\n` over lines.\r\n");
        spit(repo() / "docs/b.md",
             "> Quoted `Purse#get(1)` then `Operators\n> of Money` and `\n> bank.Purse`.\n\n"
             "- item `x.bank::Money.get`\n  more `get`\n\n```cpp\n`get`\n```\n\n"
             "get without a span, `getter`, `get ()`, \\`get, ``get``, `` `get` ``\n");
        spit(repo() / "docs/c.md", "Setext `größe` `_`\n=====\n\n`größe()` `_` <!-- `get` -->\n\n"
                                   "## Operators of Money\n\n`Operators of Money`\n"
                                   "`get` `get` `get` `get` `Store.get` `Store.get()`\n");
        spit(repo() / "docs/f.md", "`get(\n1\n)` `get(a, b) ` `` get(`x`) `` `get\t`\n\n"
                                   "> `get(\n> 1\n> )\n> ` and `get\n> `\n\n"
                                   "- `get(\n  )\n  `\n\n`get(\n    >\n)`\n\n`target` `get(1`\n");
        spit(repo() / "docs/d.md", "Nothing to see.\n");
        spit(repo() / "docs/e.md", "`get(`, `()`, `)`, `.get`, `::get`, `a::b#get()`\n");
        index();
        for (Row r = 0; r < snap_->symbols().size(); ++r) {
            all_.push_back(r);
        }
    }

    void expect_same(const DocMentions& lazy, const indexer::DocSpans& full, const Rows& asked,
                     std::size_t limit) {
        ASSERT_EQ(lazy.rows.size(), asked.size());
        bool every_row_full = true;
        for (std::size_t i = 0; i < asked.size(); ++i) {
            const auto expected = from_all(full, *snap_, asked[i], limit);
            every_row_full = every_row_full && expected.size() >= limit;
            EXPECT_EQ(lines(lazy.rows[i]), expected)
                << snap_->symbols().qualified_name(asked[i]) << ", limit " << limit;
        }
        EXPECT_EQ(lazy.complete, full.complete || every_row_full);
    }

    Rows all_;
};

TEST_F(DocMentionEquivalence, EveryDefinitionAloneAndTogether) {
    const auto full = indexer::load_doc_spans(*snap_, repo());
    for (const std::size_t limit : {std::size_t{0}, std::size_t{1}, std::size_t{5}, no_limit}) {
        for (const Row r : all_) {
            const Rows one{r};
            expect_same(indexer::doc_mentions(*snap_, repo(), one, limit), full, one, limit);
        }
        expect_same(indexer::doc_mentions(*snap_, repo(), all_, limit), full, all_, limit);
    }
    // The comparison is not between empty lists.
    for (const auto* spec : {"==", "[]", "empty?", "value=", "$", "$el", "`odd name`", "größe", "_",
                             "Purse", "Money", "Operators of Money"}) {
        const auto named = rows(spec);
        ASSERT_FALSE(named.empty()) << spec;
        EXPECT_FALSE(indexer::doc_mentions(*snap_, repo(), named, 5).rows.at(0).empty()) << spec;
    }
    const auto overloads = rows("get");
    EXPECT_GE(overloads.size(), 3U);
    expect_same(indexer::doc_mentions(*snap_, repo(), overloads, 5), full, overloads, 5);
}

TEST_F(DocMentionEquivalence, ADeadlineStopsBothBeforeTheSameFile) {
    const auto overloads = rows("get");
    const std::size_t files = indexer::load_doc_spans(*snap_, repo()).files.size();
    for (std::size_t allowed = 0; allowed <= files; ++allowed) {
        const auto after = [allowed] {
            return [allowed, asked = std::size_t{0}]() mutable { return ++asked > allowed; };
        };
        const auto full = indexer::load_doc_spans(*snap_, repo(), after());
        EXPECT_EQ(full.complete, allowed == files);
        for (const std::size_t limit : {std::size_t{1}, std::size_t{5}, no_limit}) {
            expect_same(indexer::doc_mentions(*snap_, repo(), overloads, limit, after()), full,
                        overloads, limit);
        }
    }
}

} // namespace
} // namespace ulsp::test
