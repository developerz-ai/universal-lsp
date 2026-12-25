// "Which docs name X" and docs drift answer from the code spans the index
// holds, exactly what parsing every Markdown file on disk answers.
#include "engine/index/doc_mentions.hpp"
#include "engine/watch/watcher.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <limits>
#include <map>

namespace ulsp::test {
namespace {

using analysis::extract::FileFacts;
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
    std::replace(text.begin(), text.end(), '\\', '.');
    return text;
}

/// Every Markdown file on disk, parsed whole by a fresh extraction.
std::map<std::string, FileFacts> parse_docs(const fs::path& root) {
    const auto* markdown = analysis::parse::LanguageRegistry::builtin().find("markdown");
    std::map<std::string, FileFacts> out;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (entry.path().extension() == ".md") {
            auto facts = analysis::extract::extract_file_facts(*markdown, slurp(entry.path()), {});
            out.emplace(entry.path().lexically_relative(root).generic_string(),
                        std::move(facts).value());
        }
    }
    return out;
}

/// The answer from every span of the first `files` Markdown files, in index
/// order: what doc_mentions must equal.
std::vector<std::string> from_all(const std::map<std::string, FileFacts>& docs,
                                  const indexer::IndexSnapshot& snap, Row row, std::size_t limit,
                                  std::size_t files = no_limit) {
    const std::string name(snap.symbols().name(row));
    const std::string qualified = reference(std::string(snap.symbols().qualified_name(row)));
    std::vector<DocMention> out;
    for (const auto& record : snap.files()) {
        if (record->language() != "markdown") {
            continue;
        }
        if (files-- == 0) {
            break;
        }
        const auto& facts = docs.at(record->path);
        for (std::size_t i = 0; i < facts.code_spans->size(); ++i) {
            const std::string s = reference(std::string(facts.str(facts.code_spans->text[i])));
            if (out.size() < limit &&
                (s == name || s == qualified || s.ends_with("." + qualified))) {
                out.push_back({record->path, facts.code_spans->line[i] + 1,
                               std::string(facts.str(facts.code_spans->section[i]))});
            }
        }
    }
    return lines(out);
}

TEST_F(DocMentionScan, ADeadlineAfterTheLastMentionWantedLosesNothing) {
    for (int i = 0; i < 40; ++i) {
        spit(repo() / ("docs/n" + std::to_string(i) + ".md"), "Call `parseConfig()`.\n\n"
                                                              "```ts\nparseConfig(a);\n```\n");
    }
    const auto& snap = index();
    int asked = 0;
    const auto late =
        indexer::doc_mentions(snap, rows("parseConfig"), 5, [&] { return ++asked > 10; });
    EXPECT_EQ(late.rows.at(0).size(), 5U);
    EXPECT_TRUE(late.complete);
    EXPECT_LE(asked, 10) << "it stopped once the row was full";
    const auto early = indexer::doc_mentions(snap, rows("parseConfig"), 5, [] { return true; });
    EXPECT_TRUE(early.rows.at(0).empty());
    EXPECT_FALSE(early.complete);
    EXPECT_FALSE(indexer::doc_drift(snap, [] { return true; }).complete);
    EXPECT_TRUE(indexer::doc_mentions(snap, Rows{}, 5, [] { return true; }).complete);
}

TEST_F(DocMentionScan, AnAnswerReadsNoMarkdownFromDisk) {
    spit(repo() / "docs/guide.md", "# Guide\n\nCall `parseConfig()`, never `Store.vanished`.\n");
    const auto& snap = index();
    fs::remove_all(repo() / "docs");
    EXPECT_EQ(lines(indexer::doc_mentions(snap, rows("parseConfig"), 5).rows.at(0)),
              std::vector<std::string>{"docs/guide.md:3@# Guide"});
    EXPECT_EQ(indexer::doc_drift(snap).found.size(), 1U);
}

TEST_F(DocMentionScan, APhpNameIsWrittenWithItsNamespace) {
    spit(repo() / "User.php", "<?php\nnamespace App\\Models;\n"
                              "class User { function vanish() {} }\n");
    spit(repo() / "docs/php.md", "# PHP\n\nCall `App\\Models\\User::vanish()`.\n");
    const auto& snap = index();
    EXPECT_EQ(lines(indexer::doc_mentions(snap, rows("vanish"), 5).rows.at(0)),
              std::vector<std::string>{"docs/php.md:3@# PHP"});
}

// The first save parses the file whole, the later ones against its kept tree.
// A span is about the method its `#` or `.` names, and about the other where that is all there is.
TEST_F(DocMentionScan, ARubySpanMentionsTheMethodOfItsSide) {
    spit(repo() / "publish.rb", "class Publish\n  def self.call\n  end\n\n  def call\n  end\n\n"
                                "  def flush\n  end\nend\n");
    spit(repo() / "docs/ruby.md", "# Ruby\n\n`Publish.call`\n\n`Publish#call()`\n\n"
                                  "`Publish::call`\n\n`Publish.flush`\n");
    const auto& snap = index();
    const auto mentions = [&](std::string_view spec) {
        return lines(indexer::doc_mentions(snap, rows(spec), 5).rows.at(0));
    };
    using Lines = std::vector<std::string>;
    EXPECT_EQ(mentions("Publish.call"), (Lines{"docs/ruby.md:3@# Ruby", "docs/ruby.md:7@# Ruby"}));
    EXPECT_EQ(mentions("Publish#call"), Lines{"docs/ruby.md:5@# Ruby"});
    EXPECT_EQ(mentions("Publish#flush"), Lines{"docs/ruby.md:9@# Ruby"});
}

TEST_F(DocMentionScan, AnswersFollowEverySaveOfADoc) {
    const std::string tail = "\n\n| a | `Store.get` |\n| - | - |\n| `log` | b |\n";
    spit(repo() / "docs/guide.md", "# One\n\nCall `parseConfig()`." + tail);
    auto o = options();
    o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
    index_ = open(std::move(o));
    const auto follow = [&] {
        snap_ = index_->settle().snapshot;
        const auto docs = parse_docs(repo());
        for (Row r = 0; r < snap_->symbols().size(); ++r) {
            if (snap_->symbols().live(r)) {
                const Rows one{r};
                EXPECT_EQ(lines(indexer::doc_mentions(*snap_, one, no_limit).rows.at(0)),
                          from_all(docs, *snap_, r, no_limit))
                    << snap_->symbols().qualified_name(r);
            }
        }
        return lines(indexer::doc_mentions(*snap_, rows("parseConfig"), 5).rows.at(0));
    };
    using Lines = std::vector<std::string>;
    EXPECT_EQ(follow(), Lines{"docs/guide.md:3@# One"});
    spit(repo() / "docs/guide.md", "# Two\n\nNew line.\nCall `parseConfig()`." + tail);
    EXPECT_EQ(follow(), Lines{"docs/guide.md:4@# Two"});
    spit(repo() / "docs/guide.md", "# Two\n\nNew line.\nCall `parseConfig`, ``x`." + tail);
    EXPECT_EQ(follow(), Lines{"docs/guide.md:4@# Two"});
    EXPECT_GE(index_->counters().incremental.load(), 1U);
    spit(repo() / "docs/guide.md", "# Two\n\nCall parseConfig." + tail);
    EXPECT_EQ(follow(), Lines{});
}

TEST_F(DocMentionScan, SpansInTableCellsAreMentionsAndDrift) {
    spit(repo() / "docs/table.md", "# API\n\n| call `log` | does |\n| --- | --- |\n"
                                   "| `parseConfig()` | reads `a\\|b` |\n"
                                   "| plain | `Store.vanished` and `Store.get` |\n");
    const auto& snap = index();
    const auto mentions = [&](std::string_view spec) {
        return lines(indexer::doc_mentions(snap, rows(spec), 5).rows.at(0));
    };
    EXPECT_EQ(mentions("parseConfig"), std::vector<std::string>{"docs/table.md:5@# API"});
    EXPECT_EQ(mentions("log"), std::vector<std::string>{"docs/table.md:3@# API"});
    EXPECT_EQ(mentions("Store.get"), std::vector<std::string>{"docs/table.md:6@# API"});
    const auto drift = indexer::doc_drift(snap).found;
    ASSERT_EQ(drift.size(), 1U);
    EXPECT_EQ(drift[0].span, "Store.vanished");
    EXPECT_EQ(drift[0].line, 6U);
}

TEST_F(DocMentionScan, DriftReadsNamesAsTheirLanguagesSpellThem) {
    spit(repo() / "lib/coin.rb", "class Coin\n  def empty?\n    false\n  end\n\n"
                                 "  def value=(v)\n    @v = v\n  end\n\n"
                                 "  def face\n    1\n  end\nend\n");
    spit(repo() / "docs/names.md",
         "Gone: `Coin#full?`, `Coin#spend!`, `Coin#size=`, `Coin::full?()`, `Store.größe`.\n\n"
         "Here: `Coin#empty?`, `Coin.empty?()`, `Coin#value=(2)`, `Coin.face`.\n\n"
         "Prose: `Coin?`, `Coin!`, `Coin.face?`, `Coin.face!`, `Coin.a?b`, `Coin.x=1`,\n"
         "`Store.get…`, `Store.→`, `Store.«x»`, `Coin.?`, `Coin.gone??`, `Coin.rb?.x`.\n\n"
         "Files: `Store.md`, `docs/Store.md`.\n\n"
         "Calls of what is not there: `Coin#face=(2)`, `Coin.face?()`; prose: `Coin#face=`.\n"
         "A call names no file: `Store.md()`.\n");
    spit(repo() / "docs/Store.md", "Plain.\n");
    const auto& snap = index();
    std::vector<std::string> spans;
    for (const auto& d : indexer::doc_drift(snap).found) {
        spans.push_back(d.span);
    }
    EXPECT_EQ(spans, (std::vector<std::string>{"Coin#full?", "Coin#size=", "Coin#spend!",
                                               "Coin::full?()", "Store.größe", "Coin#face=(2)",
                                               "Coin.face?()", "Store.md()"}));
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
        spit(repo() / "docs/g.md", "## Cells\n\n| `get` | `Money::get()` |\n| :-: | --- |\n"
                                   "| x `Purse.get` y | `get\\|x` `get` |\n| `get` |\n\n"
                                   "> | q `get` |\n> | --- |\n> | `bank.Purse` |\n");
        index();
        docs_ = parse_docs(repo());
        for (Row r = 0; r < snap_->symbols().size(); ++r) {
            all_.push_back(r);
        }
    }

    /// `files`: how many Markdown files a deadline let the answer see.
    void expect_same(const DocMentions& got, const Rows& asked, std::size_t limit,
                     std::size_t files = no_limit) {
        ASSERT_EQ(got.rows.size(), asked.size());
        bool every_row_full = true;
        for (std::size_t i = 0; i < asked.size(); ++i) {
            const auto expected = from_all(docs_, *snap_, asked[i], limit, files);
            every_row_full = every_row_full && expected.size() >= limit;
            EXPECT_EQ(lines(got.rows[i]), expected)
                << snap_->symbols().qualified_name(asked[i]) << ", limit " << limit;
        }
        EXPECT_EQ(got.complete, files >= docs_.size() || every_row_full);
    }

    std::map<std::string, FileFacts> docs_;
    Rows all_;
};

TEST_F(DocMentionEquivalence, EveryDefinitionAloneAndTogether) {
    const auto check = [&] {
        for (const std::size_t limit : {std::size_t{0}, std::size_t{1}, std::size_t{5}, no_limit}) {
            for (const Row r : all_) {
                const Rows one{r};
                expect_same(indexer::doc_mentions(*snap_, one, limit), one, limit);
            }
            expect_same(indexer::doc_mentions(*snap_, all_, limit), all_, limit);
        }
    };
    check();
    // The comparison is not between empty lists.
    for (const auto* spec : {"==", "[]", "empty?", "value=", "$", "$el", "`odd name`", "größe", "_",
                             "Purse", "Money", "Operators of Money"}) {
        const auto named = rows(spec);
        ASSERT_FALSE(named.empty()) << spec;
        EXPECT_FALSE(indexer::doc_mentions(*snap_, named, 5).rows.at(0).empty()) << spec;
    }
    const auto overloads = rows("get");
    EXPECT_GE(overloads.size(), 3U);
    expect_same(indexer::doc_mentions(*snap_, overloads, 5), overloads, 5);

    // The same from the cache, whose facts decode on use.
    ASSERT_TRUE(index_->checkpoint().has_value());
    const auto symbols = snap_->symbols().size();
    index_ = open();
    index_->load_answers();
    snap_ = index_->snapshot();
    ASSERT_EQ(snap_->symbols().size(), symbols);
    const auto decoded = [&] {
        return std::any_of(snap_->files().begin(), snap_->files().end(), [](const auto& record) {
            return !record->is_config() && record->extracted->decoded();
        });
    };
    EXPECT_FALSE(decoded());
    check();
    EXPECT_FALSE(decoded()) << "a docs query keeps no file's facts in the heap";
}

TEST_F(DocMentionEquivalence, ADeadlineStopsBeforeAFile) {
    const auto overloads = rows("get");
    for (std::size_t allowed = 0; allowed <= docs_.size(); ++allowed) {
        for (const std::size_t limit : {std::size_t{1}, std::size_t{5}, no_limit}) {
            expect_same(indexer::doc_mentions(*snap_, overloads, limit,
                                              [allowed, asked = std::size_t{0}]() mutable {
                                                  return ++asked > allowed;
                                              }),
                        overloads, limit, allowed);
        }
    }
}

} // namespace
} // namespace ulsp::test
